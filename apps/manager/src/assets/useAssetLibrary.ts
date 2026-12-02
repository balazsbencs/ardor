import { useRef, useState } from "react";

import { ArdorApiError } from "../api/errors";
import type { Asset, AssetKind } from "../api/types";
import { useDeviceSession } from "../connection/deviceSession";
import { usePresetEditorContext } from "../presets/editor/EditorContext";
import { failureReason as reason, useAssetQueue } from "./AssetQueue";
import { missingFiles } from "./assetUsage";
import { KIND_EXTENSIONS, visibleAssets, type AssetSort } from "./libraryView";
import { renameDraftActions } from "./renameDraft";
import { modelFolder } from "./libraryView";
import type { ModelLibraryEdit } from "../api/types";
import { routeKind } from "./uploadQueue";

/** The Assets view state. The upload queue and the notices live in AssetQueueProvider, above the views. */
export function useAssetLibrary(initialKind: AssetKind = "models") {
  const session = useDeviceSession();
  const editor = usePresetEditorContext();
  const latest = useRef({ session, editor });
  latest.current = { session, editor };

  const [kind, setKindState] = useState<AssetKind>(initialKind);
  const [query, setQuery] = useState("");
  const [folder, setFolder] = useState<string>();
  const [favoritesOnly, setFavoritesOnly] = useState(false);
  const [sort, setSort] = useState<AssetSort>("name");
  const [checked, setChecked] = useState<Set<string>>(new Set());
  const [openId, setOpenId] = useState<string>();
  const [confirmDelete, setConfirmDelete] = useState(false);
  const { queue, dispatchQueue, notice, error, setNotice, setError, refreshLists } = useAssetQueue();

  const inventory = { models: session.models, irs: session.irs, reverbIrs: session.reverbIrs };
  const files = kind === "models" ? session.models : kind === "irs" ? session.irs : session.reverbIrs;
  const modelFolders = [...new Set(session.models.map(modelFolder))].sort();
  const candidates = kind !== "models" || query.trim() ? files : files.filter((asset) =>
    favoritesOnly ? asset.favoriteRank !== undefined : folder === undefined || modelFolder(asset) === folder);
  const visible = visibleAssets(candidates, query, sort, session.assetUsage);
  if (kind === "models" && favoritesOnly && !query.trim()) visible.sort((a, b) => (a.favoriteRank ?? 0) - (b.favoriteRank ?? 0));

  const setKind = (next: AssetKind) => {
    setKindState(next);
    setChecked(new Set());
    setConfirmDelete(false);
    setOpenId(undefined);
  };

  // Any change to the selection withdraws a pending delete question, so the person never confirms a different set.
  const toggleChecked = (id: string) => {
    setConfirmDelete(false);
    setChecked((current) => {
      const next = new Set(current);
      if (!next.delete(id)) next.add(id);
      return next;
    });
  };
  const toggleAll = () => {
    setConfirmDelete(false);
    setChecked((current) =>
      visible.length > 0 && visible.every(({ id }) => current.has(id)) ? new Set() : new Set(visible.map(({ id }) => id)));
  };
  const clearChecked = () => {
    setConfirmDelete(false);
    setChecked(new Set());
  };
  const announce = (message: string) => {
    setError(undefined);
    setNotice(message);
  };

  const enqueue = (incoming: File[], replace = false, destination = folder, exactID?: string) => {
    if (incoming.length === 0) return;
    setError(undefined);
    setNotice(undefined);
    const names = (list: Asset[]) => list.map(({ filename }) => filename);
    dispatchQueue({
      type: "enqueue", files: incoming, openKind: kind, folder: destination, exactID, exactModelPaths: session.client?.supportsNAMFolders, replace,
      existing: { models: session.models.map(({ id }) => id), irs: names(session.irs), "reverb-irs": names(session.reverbIrs) },
    });
    setOpenId(undefined);
    const routed = incoming.map(({ name }) => routeKind(name, kind)).find((value) => value !== undefined);
    if (routed && routed !== kind) setKind(routed);
  };

  const replaceFile = (asset: Asset, file: File) => {
    const exact = kind === "models" && session.client?.supportsNAMFolders;
    if (kind === "models" && !exact && !/^[\p{L}\p{N}_.-]+\.nam$/u.test(asset.id)) {
      setError("Update the pedal before replacing this model in place.");
      return;
    }
    enqueue([new File([file], asset.filename)], true, "", exact ? asset.id : undefined);
  };

  const editModel = async (id: string, update: ModelLibraryEdit) => {
    try {
      await session.client?.editModelLibrary?.(id, update);
      await refreshLists("models", "The model library did not refresh.");
    } catch (reason) {
      await refreshLists("models", "The model library did not refresh.");
      setError(reason instanceof Error ? reason.message : "Could not update the model library.");
    }
  };

  const followRenameInDraft = (asset: Asset, newPath: string) => {
    const { session: live, editor: ed } = latest.current;
    if (!ed.dirty) {
      if (live.current) live.selectLocation(live.current.location).catch((failure) => setError(reason(failure, "Could not reload the preset.")));
      return;
    }
    renameDraftActions(ed.present, ed.allBlocks, asset.path, newPath).forEach((action) => ed.dispatch(action));
  };

  const rename = async (asset: Asset, filename: string): Promise<string | undefined> => {
    const name = filename.trim();
    const extension = KIND_EXTENSIONS[kind];
    if (!name) return "Type a file name.";
    if (!name.toLowerCase().endsWith(extension)) return `The name must end in ${extension}.`;
    if (!session.client) return "Connect to the pedal to rename files.";
    try {
      const response = await session.client.renameAsset(kind, asset.id, name);
      followRenameInDraft(asset, response.asset.path);
      const count = response.updatedPresetCount;
      setError(undefined);
      setNotice(`Renamed to ${response.asset.filename}.${count > 0 ? ` ${count} saved preset${count === 1 ? "" : "s"} ${count === 1 ? "uses" : "use"} the new name.` : ""}`);
      setChecked(new Set());
      const renamedId = response.asset.id ?? response.asset.filename;
      setOpenId((current) => (current === asset.id ? renamedId : current));
    } catch (failure) {
      if (failure instanceof ArdorApiError && failure.code === "asset_exists") return "A file with that name is already on the pedal.";
      return reason(failure, `Could not rename ${asset.filename}.`);
    }
    await refreshLists(kind, `Renamed ${asset.filename}, but the file list did not refresh.`);
    return undefined;
  };

  const askDelete = (ids?: string[]) => {
    if (ids) setChecked(new Set(ids));
    setConfirmDelete(true);
  };
  const cancelDelete = () => setConfirmDelete(false);

  const deleteChecked = async () => {
    const targets = files.filter(({ id }) => checked.has(id));
    setConfirmDelete(false);
    if (!session.client || targets.length === 0) return;
    setError(undefined);
    setNotice(undefined);
    const failed: string[] = [];
    const deletedIds = new Set<string>();
    for (const asset of targets) {
      try {
        await session.client.deleteAsset(kind, asset.id);
        deletedIds.add(asset.id);
      } catch {
        failed.push(asset.filename);
      }
    }
    setOpenId((current) => (current !== undefined && deletedIds.has(current) ? undefined : current));
    setChecked(new Set());
    const partial = failed.length > 0 ? `Could not delete ${failed.join(", ")}.` : undefined;
    if (partial) setError(partial);
    else setNotice(`${targets.length === 1 ? targets[0].filename : `${targets.length} files`} deleted from the pedal.`);
    await refreshLists(kind, "The file list did not refresh.", partial);
  };

  return {
    folder, setFolder, modelFolders, favoritesOnly, setFavoritesOnly, editModel,
    kind, setKind, query, setQuery, sort, setSort, visible, files, checked, toggleChecked, toggleAll, clearChecked, announce,
    openId, setOpenId, queue,
    enqueue: (incoming: File[]) => enqueue(incoming),
    resolve: (id: number, choice: "replace" | "skip") => dispatchQueue({ type: "resolve", id, choice }),
    dismiss: (id: number) => dispatchQueue({ type: "dismiss", id }),
    replaceFile, rename, confirmDelete, askDelete, cancelDelete, deleteChecked,
    notice, error, usage: session.assetUsage, missing: missingFiles(session.assetUsage, inventory),
  };
}

export type AssetLibrary = ReturnType<typeof useAssetLibrary>;
