import { useState } from "react";
import { assetLabel, matchesAsset, modelFolder } from "../assets/libraryView";
import { FolderOpen } from "lucide-react";

import type { AssetKind } from "../api/types";
import { useDeviceSession } from "../connection/deviceSession";
import { fileStem } from "../ui/format";

const LABELS: Record<AssetKind, string> = { models: "NAM model", irs: "Cabinet IR", "reverb-irs": "Reverb IR" };

export function FilePicker({ label, kind, value, gearType, onChange, onManage }: { label?: string; kind: AssetKind; value: string; gearType?: "amp" | "pedal"; onChange(path: string): void; onManage(): void }) {
  const [query, setQuery] = useState("");
  const [folder, setFolder] = useState("");
  const session = useDeviceSession();
  const files = kind === "models" ? session.models.filter((file) => !gearType || file.path === value || (file.nam?.gearType ?? "amp") === gearType)
    : kind === "irs" ? session.irs
      // A convolution reverb may still point at an installed cabinet IR, so keep that one listed.
      : [...session.reverbIrs, ...session.irs.filter(({ path }) => path === value)];
  const folders = [...new Set(files.map(modelFolder))].filter(Boolean).sort();
  const favorites = files.some(({favoriteRank}) => favoriteRank !== undefined);
  const scope = folder || (favorites ? "favorites" : "all");
  const needle = query.trim().toLowerCase();
  const choices = kind !== "models" ? files : files.filter((file) => file.path === value || (
    needle ? matchesAsset(file, needle) : scope === "all" ||
      (scope === "favorites" ? file.favoriteRank !== undefined : modelFolder(file) === scope.slice(7))));
  if (kind === "models" && !needle && scope === "favorites") choices.sort((a,b) => (a.favoriteRank ?? Infinity) - (b.favoriteRank ?? Infinity));
  const missing = value !== "" && !files.some(({ path }) => path === value);
  return (
    <div className="lb-ctl lb-ctl--wide">
      <div className="lb-ctl__top"><span className="lb-ctl__label">{label ?? LABELS[kind]}</span>
        <button type="button" className="lb-ctl__share" onClick={onManage}><FolderOpen size={12} /> Manage files</button></div>
      {missing && <p className="lb-missing">{value.split("/").pop()} is not on the pedal. Pick another file, or upload it in Assets.</p>}
      {kind === "models" && <div className="nam-folder-control">
        <input type="search" aria-label="Search NAM models" value={query} onChange={(event) => setQuery(event.target.value)} />
        {(favorites || folders.length > 0) && <select aria-label="NAM folder" value={scope} onChange={(event) => { setFolder(event.target.value); setQuery(""); }}>
          {favorites && <option value="favorites">Favorites</option>}
          <option value="all">All models</option>
          <option value="folder:">Loose files</option>
          {folders.map((name) => <option key={name} value={"folder:" + name}>{name}</option>)}
        </select>}
      </div>}
      <div className="lb-choice" role="radiogroup" aria-label={label ?? LABELS[kind]}>
        {choices.map((file) => <button disabled={file.nam?.supported === false} title={file.nam?.error} key={file.id} type="button" role="radio" aria-checked={file.path === value} onClick={() => onChange(file.path)}>{kind === "models" ? assetLabel(file) + (modelFolder(file) ? " · " + modelFolder(file) : "") : fileStem(file.filename)}</button>)}
        {choices.length === 0 && <span className="lb-note">{files.length === 0 ? "No files yet. Use Manage files to upload one." : "No matching models."}</span>}
      </div>
    </div>
  );
}
