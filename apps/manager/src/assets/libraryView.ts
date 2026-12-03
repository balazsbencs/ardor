import type { Asset, AssetKind, AssetUsageEntry } from "../api/types";
import { fileStem } from "../ui/format";
import { usedBy } from "./assetUsage";

export const assetLabel = (asset: Asset) => asset.displayName || fileStem(asset.filename);
export const modelFolder = (asset: Asset) => asset.path.slice("models/".length, asset.path.lastIndexOf("/"));
export function modelDetails(files: readonly Asset[]): Map<string, string> {
  const identity = (asset: Asset) => JSON.stringify([modelFolder(asset), assetLabel(asset).toUpperCase()]);
  const counts = new Map<string, number>();
  for (const asset of files) {
    const key = identity(asset);
    counts.set(key, (counts.get(key) ?? 0) + 1);
  }
  return new Map(files.map((asset) => {
    const folder = modelFolder(asset);
    const detail = (counts.get(identity(asset)) ?? 0) > 1
      ? [asset.filename, folder].filter(Boolean).join(" · ")
      : folder;
    return [asset.id, detail];
  }));
}

export const matchesAsset = (asset: Asset, needle: string) => [asset.filename, asset.displayName, asset.path]
  .some((value) => value?.toLowerCase().includes(needle));

export type AssetSort = "name" | "size" | "used";

export const KIND_LABELS: Record<AssetKind, string> = { models: "NAM models", irs: "Cabinet IRs", "reverb-irs": "Reverb IRs" };
export const KIND_EXTENSIONS: Record<AssetKind, ".nam" | ".wav"> = { models: ".nam", irs: ".wav", "reverb-irs": ".wav" };

/** Filters by file name and orders: name A-Z, size largest first, or most used first (then name). */
export function visibleAssets(files: Asset[], query: string, sort: AssetSort, usage: AssetUsageEntry[] | undefined): Asset[] {
  const needle = query.trim().toLowerCase();
  const useCount = (asset: Asset) => usedBy(usage, asset.path)?.length ?? 0;
  const byName = (a: Asset, b: Asset) => assetLabel(a).localeCompare(assetLabel(b)) || a.path.localeCompare(b.path);
  const order = sort === "size" ? (a: Asset, b: Asset) => b.sizeBytes - a.sizeBytes || byName(a, b)
    : sort === "used" ? (a: Asset, b: Asset) => useCount(b) - useCount(a) || byName(a, b)
    : byName;
  return files.filter((asset) => matchesAsset(asset, needle)).sort(order);
}
