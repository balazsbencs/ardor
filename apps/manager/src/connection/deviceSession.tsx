import {
  createContext,
  type PropsWithChildren,
  useContext,
  useEffect,
  useMemo,
  useRef,
  useState,
} from "react";

import { ArdorApiClient, type ApiClientConfig } from "../api/client";
import { ArdorApiError } from "../api/errors";
import { newRequestId } from "../api/requestId";
import type { ManagerTransport } from "../api/transport";
import type {
  ApplyPresetResponse,
  ApplyPresetStatus,
  Asset,
  AssetKind,
  AssetUsageEntry,
  DeviceStatus,
  Preset,
  PresetSlot,
  PresetSlotSummary,
} from "../api/types";
import type { PresetLocation } from "../presets/editor/editorTypes";
import { createEmptyPreset } from "../presets/editor/presetFactory";
import { defaultDeviceBaseUrl, isDeviceHostedRuntime } from "../runtime/platform";

export type SessionStatus = "disconnected" | "connecting" | "connected" | "error";

export type SessionPreset = {
  location: PresetLocation;
  preset: Preset;
  exists: boolean;
  revision?: string;
  /** Changes on every real load (connect, slot select, reload). A save keeps it, so the editor keeps its state. */
  loadId: number;
};

type LoadedPreset = Omit<SessionPreset, "loadId">;

let loadSeq = 0;
const loaded = (preset: LoadedPreset): SessionPreset => ({ ...preset, loadId: ++loadSeq });

export type DeviceClientFactory = (config: ApiClientConfig) => ManagerTransport;

type BusyState = { save: boolean; apply: boolean; upload: boolean };

export type DeviceSessionValue = {
  status: SessionStatus;
  baseUrl: string;
  device?: DeviceStatus;
  client?: ManagerTransport;
  models: Asset[];
  irs: Asset[];
  reverbIrs: Asset[];
  assetUsage?: AssetUsageEntry[];
  supportsReverbIrs: boolean;
  presets: PresetSlotSummary[];
  current?: SessionPreset;
  error?: Error;
  needsTokenFocus: boolean;
  busy: BusyState;
  connect(baseUrl: string, token?: string): Promise<void>;
  disconnect(): void;
  selectLocation(location: PresetLocation): Promise<void>;
  refreshAssets(kind?: AssetKind): Promise<void>;
  refreshAssetUsage(): Promise<void>;
  refreshPresets(): Promise<void>;
  saveCurrent(preset: Preset): Promise<PresetSlot | undefined>;
  applyCurrent(sceneId?: string): Promise<ApplyPresetResponse | undefined>;
  recallScene?(sceneId: string): Promise<boolean>;
  uploadAsset(kind: AssetKind, file: File, overwrite: boolean, relativePath?: string): Promise<Asset | undefined>;
};

export async function waitForApplyResult(
  client: ManagerTransport,
  response: ApplyPresetResponse,
  timeoutMs = 15_000,
  pollIntervalMs = 100,
): Promise<ApplyPresetResponse> {
  if (!response.id || !client.getApplyStatus) return response;
  const deadline = Date.now() + timeoutMs;
  let status: ApplyPresetStatus = {
    id: response.id,
    state: response.state ?? "pending",
    bank: response.bank,
    slot: response.slot,
    message: response.message,
  };
  while (status.state === "pending" && Date.now() < deadline) {
    await new Promise((resolve) => setTimeout(resolve, pollIntervalMs));
    status = await client.getApplyStatus(response.id);
  }
  if (status.state === "rejected" || status.state === "superseded") {
    throw new Error(status.message ?? `Preset apply ${status.state}.`);
  }
  if (status.state === "pending") {
    throw new Error(`Preset apply timed out after ${Math.ceil(timeoutMs / 1000)} seconds.`);
  }
  return { ...response, state: status.state, message: status.message ?? response.message };
}

const baseUrlKey = "ardor-manager.base-url";
const locationKey = (baseUrl: string) => `ardor-manager.location:${baseUrl}`;
const defaultBusy: BusyState = { save: false, apply: false, upload: false };

export const DeviceSessionContext = createContext<DeviceSessionValue | undefined>(undefined);

function storedLocation(baseUrl: string): PresetLocation | undefined {
  try {
    const value = JSON.parse(localStorage.getItem(locationKey(baseUrl)) ?? "null") as unknown;
    if (typeof value !== "object" || value === null) return undefined;
    const location = value as Record<string, unknown>;
    return Number.isInteger(location.bank) && Number.isInteger(location.slot)
      && Number(location.bank) >= 0 && Number(location.bank) <= 99
      && Number(location.slot) >= 0 && Number(location.slot) <= 3
      ? { bank: Number(location.bank), slot: Number(location.slot) }
      : undefined;
  } catch {
    return undefined;
  }
}

function hasPreset(summaries: PresetSlotSummary[], location: PresetLocation): boolean {
  return summaries.some(({ bank, slot, exists }) => bank === location.bank && slot === location.slot && exists);
}

async function loadAssetUsage(client: ManagerTransport): Promise<AssetUsageEntry[] | undefined> {
  if (!client.getAssetUsage) return undefined;
  try {
    return await client.getAssetUsage();
  } catch {
    // Usage is auxiliary: older firmware may lack the route, so treat any
    // failure as "unknown" rather than failing the caller's operation.
    return undefined;
  }
}

async function loadReverbIrInventory(client: ManagerTransport): Promise<{ assets: Asset[]; supported: boolean }> {
  try {
    return { assets: await client.listAssets("reverb-irs"), supported: true };
  } catch (reason) {
    if (reason instanceof ArdorApiError
        && (reason.status === 404
          || reason.code === "invalid_asset_kind"
          || reason.code === "asset_kind_not_found")) {
      return { assets: [], supported: false };
    }
    throw reason;
  }
}

async function loadInitialPreset(
  client: ManagerTransport,
  baseUrl: string,
  device: DeviceStatus,
  summaries: PresetSlotSummary[],
): Promise<LoadedPreset> {
  if (device.active && hasPreset(summaries, device.active)) {
    try {
      const response = await client.getPreset(device.active.bank, device.active.slot);
      return { location: { bank: response.bank, slot: response.slot }, preset: response.preset, exists: true, revision: response.revision };
    } catch {
      // A stale optional active location falls through to the local selection.
    }
  }
  const location = storedLocation(baseUrl) ?? { bank: 0, slot: 0 };
  if (!hasPreset(summaries, location)) {
    return { location, preset: createEmptyPreset(), exists: false, revision: "missing" };
  }
  try {
    const response = await client.getPreset(location.bank, location.slot);
    return { location, preset: response.preset, exists: true, revision: response.revision };
  } catch {
    const fallback = { bank: 0, slot: 0 };
    if (hasPreset(summaries, fallback)) {
      const response = await client.getPreset(fallback.bank, fallback.slot);
      return { location: fallback, preset: response.preset, exists: true, revision: response.revision };
    }
    return { location: fallback, preset: createEmptyPreset(), exists: false, revision: "missing" };
  }
}

export function DeviceSessionProvider({
  children,
  clientFactory = (config) => new ArdorApiClient(config),
  autoConnect = isDeviceHostedRuntime(),
  connectionId,
}: PropsWithChildren<{ clientFactory?: DeviceClientFactory; autoConnect?: boolean; connectionId?: string }>) {
  const initialBaseUrl = connectionId ?? (isDeviceHostedRuntime()
    ? defaultDeviceBaseUrl()
    : localStorage.getItem(baseUrlKey) ?? defaultDeviceBaseUrl());
  const [status, setStatus] = useState<SessionStatus>("disconnected");
  const [baseUrl, setBaseUrl] = useState(initialBaseUrl);
  const [device, setDevice] = useState<DeviceStatus>();
  const [client, setClient] = useState<ManagerTransport>();
  const [models, setModels] = useState<Asset[]>([]);
  const [irs, setIrs] = useState<Asset[]>([]);
  const [reverbIrs, setReverbIrs] = useState<Asset[]>([]);
  const [supportsReverbIrs, setSupportsReverbIrs] = useState(false);
  const [assetUsage, setAssetUsage] = useState<AssetUsageEntry[]>();
  const [presets, setPresets] = useState<PresetSlotSummary[]>([]);
  const [current, setCurrent] = useState<SessionPreset>();
  const [error, setError] = useState<Error>();
  const [needsTokenFocus, setNeedsTokenFocus] = useState(false);
  const [busy, setBusy] = useState(defaultBusy);
  const connecting = useRef(false);
  const autoConnectAttempted = useRef(false);
  const operationBusy = useRef(defaultBusy);
  const activeRefreshRevision = useRef(0);
  const savedRevision = useRef<{ loadId: number; revision?: string } | undefined>(undefined);

  const setOperationBusy = (kind: keyof BusyState, value: boolean) => {
    operationBusy.current = { ...operationBusy.current, [kind]: value };
    setBusy(operationBusy.current);
  };

  const connect = async (nextBaseUrl: string, token?: string) => {
    if (connecting.current) return;
    connecting.current = true;
    setStatus("connecting");
    setError(undefined);
    setNeedsTokenFocus(false);
    const normalizedBaseUrl = nextBaseUrl.replace(/\/+$/, "");
    const nextClient = clientFactory({ baseUrl: normalizedBaseUrl, token: token || undefined });
    try {
      const nextDevice = await nextClient.getDevice();
      const [nextModels, nextIrs, nextReverbInventory, nextUsage, nextPresets] = await Promise.all([
        nextClient.listAssets("models"),
        nextClient.listAssets("irs"),
        loadReverbIrInventory(nextClient),
        loadAssetUsage(nextClient),
        nextClient.listPresets(),
      ]);
      const nextCurrent = await loadInitialPreset(nextClient, normalizedBaseUrl, nextDevice, nextPresets);
      if (!connectionId) localStorage.setItem(baseUrlKey, normalizedBaseUrl);
      localStorage.setItem(locationKey(normalizedBaseUrl), JSON.stringify(nextCurrent.location));
      setBaseUrl(normalizedBaseUrl);
      setClient(nextClient);
      setDevice(nextDevice);
      setModels(nextModels);
      setIrs(nextIrs);
      setReverbIrs(nextReverbInventory.assets);
      setSupportsReverbIrs(nextReverbInventory.supported);
      setAssetUsage(nextUsage);
      setPresets(nextPresets);
      setCurrent(loaded(nextCurrent));
      setStatus("connected");
    } catch (reason) {
      const nextError = reason instanceof Error ? reason : new Error("Connection failed");
      setClient(undefined);
      setDevice(undefined);
      setCurrent(undefined);
      setStatus("error");
      setError(nextError);
      setNeedsTokenFocus(nextError instanceof ArdorApiError && nextError.status === 401);
    } finally {
      connecting.current = false;
    }
  };

  const disconnect = () => {
    setStatus("disconnected");
    setClient(undefined);
    setDevice(undefined);
    setModels([]);
    setIrs([]);
    setReverbIrs([]);
    setSupportsReverbIrs(false);
    setAssetUsage(undefined);
    setPresets([]);
    setCurrent(undefined);
    setError(undefined);
    setNeedsTokenFocus(false);
  };

  const selectLocation = async (location: PresetLocation) => {
    if (!client || status !== "connected") return;
    let next: LoadedPreset;
    if (hasPreset(presets, location)) {
      const response = await client.getPreset(location.bank, location.slot);
      next = { location, preset: response.preset, exists: true, revision: response.revision };
    } else {
      next = { location, preset: createEmptyPreset(), exists: false, revision: "missing" };
    }
    localStorage.setItem(locationKey(baseUrl), JSON.stringify(location));
    setCurrent(loaded(next));
  };

  const refreshAssets = async (kind?: AssetKind) => {
    if (!client) return;
    if (!kind || kind === "models") setModels(await client.listAssets("models"));
    if (!kind || kind === "irs") setIrs(await client.listAssets("irs"));
    if (supportsReverbIrs && (!kind || kind === "reverb-irs")) {
      setReverbIrs(await client.listAssets("reverb-irs"));
    }
    setAssetUsage(await loadAssetUsage(client));
  };

  const refreshAssetUsage = async () => {
    if (!client) return;
    setAssetUsage(await loadAssetUsage(client));
  };

  const refreshPresets = async () => {
    if (client) setPresets(await client.listPresets());
  };

  const saveCurrent = async (preset: Preset) => {
    if (!client || !current || operationBusy.current.save) return undefined;
    setOperationBusy("save", true);
    try {
      const revision = savedRevision.current?.loadId === current.loadId ? savedRevision.current?.revision : current.revision;
      const response = revision
        ? await client.savePreset(current.location.bank, current.location.slot, preset, revision)
        : await client.savePreset(current.location.bank, current.location.slot, preset);
      savedRevision.current = { loadId: current.loadId, revision: response.revision };
      ++activeRefreshRevision.current;
      // Same loadId: the editor marks the draft saved and keeps selection, scene and undo history.
      setCurrent((loaded) => loaded?.loadId === current.loadId
        ? { ...loaded, preset: response.preset, exists: true, revision: response.revision } : loaded);
      setDevice((previous) => previous?.active
        && previous.active.bank === current.location.bank
        && previous.active.slot === current.location.slot
        ? { ...previous, active: { ...previous.active, storedRevisionMatches: false } }
        : previous);
      return response;
    } finally {
      setOperationBusy("save", false);
    }
  };

  const applyCurrent = async (sceneId?: string) => {
    if (!client || !current || operationBusy.current.apply) return undefined;
    ++activeRefreshRevision.current;
    setOperationBusy("apply", true);
    try {
      const revision = savedRevision.current?.loadId === current.loadId ? savedRevision.current?.revision : current.revision;
      const response = revision
        ? await client.applyPreset(current.location.bank, current.location.slot, sceneId, revision)
        : await client.applyPreset(current.location.bank, current.location.slot, sceneId);
      const result = await waitForApplyResult(client, response);
      if (result.state === "applied") {
        const refreshed = await client.getDevice();
        setDevice(refreshed);
        return { ...result, generation: refreshed.active?.generation };
      }
      return result;
    } finally {
      setOperationBusy("apply", false);
    }
  };

  const recallScene = async (sceneId: string) => {
    const generation = device?.active?.generation;
    if (!client?.recallScene || !generation || !current) return false;
    if (device.active?.bank !== current.location.bank || device.active.slot !== current.location.slot) return false;
    // Acceptance acknowledges queueing. The status poll reports what is live.
    const requestId = newRequestId();
    const response = await client.recallScene(sceneId, generation, requestId);
    if (!response.accepted) throw new Error(response.message ?? "The pedal rejected the scene recall.");
    if (response.state !== "queued" || !client.getSceneRecallStatus) return true;
    const deadline = Date.now() + 13_000;
    while (Date.now() < deadline) {
      const result = await client.getSceneRecallStatus(generation, requestId);
      if (result.state === "applied") return true;
      if (result.state !== "queued") throw new Error(result.message ?? `Scene recall ${result.state}.`);
      await new Promise((resolve) => setTimeout(resolve, 100));
    }
    throw new Error("The pedal did not confirm the scene recall.");
  };

  const uploadAsset = async (kind: AssetKind, file: File, overwrite: boolean, relativePath?: string) => {
    if (!client || operationBusy.current.upload) return undefined;
    setOperationBusy("upload", true);
    try {
      return relativePath ? await client.uploadAsset(kind, file, overwrite, relativePath) : await client.uploadAsset(kind, file, overwrite);
    } finally {
      setOperationBusy("upload", false);
    }
  };

  useEffect(() => {
    if (!autoConnect || autoConnectAttempted.current) return;
    autoConnectAttempted.current = true;
    void connect(initialBaseUrl);
  }, [autoConnect, initialBaseUrl]);

  useEffect(() => {
    if (!client || status !== "connected") return;
    let cancelled = false;
    let refreshing = false;
    const refreshActivePreset = async () => {
      if (refreshing || operationBusy.current.apply) return;
      refreshing = true;
      const revision = activeRefreshRevision.current;
      try {
        const nextDevice = await client.getDevice();
        if (!cancelled && revision === activeRefreshRevision.current) {
          setDevice((previous) => previous ? { ...previous, active: nextDevice.active } : nextDevice);
        }
      } catch {
        if (!cancelled && revision === activeRefreshRevision.current) {
          setDevice((previous) => previous ? { ...previous, active: undefined } : previous);
        }
      } finally {
        refreshing = false;
      }
    };
    const timer = window.setInterval(() => void refreshActivePreset(), 2_000);
    return () => {
      cancelled = true;
      window.clearInterval(timer);
    };
  }, [client, status]);

  const value = useMemo<DeviceSessionValue>(() => ({
    status, baseUrl, device, client, models, irs, reverbIrs, supportsReverbIrs, assetUsage,
    presets, current, error, needsTokenFocus, busy,
    connect, disconnect, selectLocation, refreshAssets, refreshAssetUsage, refreshPresets, saveCurrent, applyCurrent, recallScene, uploadAsset,
  }), [status, baseUrl, device, client, models, irs, reverbIrs, supportsReverbIrs, assetUsage,
    presets, current, error, needsTokenFocus, busy]);

  return <DeviceSessionContext.Provider value={value}>{children}</DeviceSessionContext.Provider>;
}

export function useDeviceSession(): DeviceSessionValue {
  const session = useContext(DeviceSessionContext);
  if (!session) throw new Error("useDeviceSession must be used within DeviceSessionProvider");
  return session;
}
