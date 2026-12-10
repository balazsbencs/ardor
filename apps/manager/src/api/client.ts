import { PreviewConnection } from "./preview";
import type { ModelLibraryEdit } from "./types";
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
  RenameAssetResponse,
  RecallSceneResponse,
  SceneRecallStatus,
  WiFiSettings,
  WiFiSettingsUpdate,
  UpdateStatus,
	BackupRestoreResult,
} from "./types";
import { ArdorApiError } from "./errors";
import type { ManagerTransport } from "./transport";

type FetchImpl = typeof fetch;

export type ApiClientConfig = {
  baseUrl: string;
  token?: string;
  fetchImpl?: FetchImpl;
  timeoutMs?: number;
};

export class ArdorApiClient implements ManagerTransport {
  private readonly baseUrl: string;
  private readonly token?: string;
  private readonly fetchImpl: FetchImpl;
  private readonly timeoutMs: number;

  constructor(config: ApiClientConfig) {
    this.baseUrl = config.baseUrl.replace(/\/+$/, "");
    this.token = config.token;
    this.fetchImpl = config.fetchImpl ?? globalThis.fetch.bind(globalThis);
    this.timeoutMs = config.timeoutMs ?? 10_000;
  }

  openPreview(): Promise<PreviewConnection> {
    return PreviewConnection.connect(this.baseUrl, this.token);
  }

  getDevice(): Promise<DeviceStatus> {
    return this.request<DeviceStatus>("/api/device");
  }

  getWiFiSettings(): Promise<WiFiSettings> {
    return this.request<WiFiSettings>("/api/settings/wifi");
  }

  updateWiFiSettings(settings: WiFiSettingsUpdate): Promise<WiFiSettings> {
    return this.request<WiFiSettings>("/api/settings/wifi", {
      method: "PUT",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(settings),
    });
  }

  getUpdateStatus(): Promise<UpdateStatus> {
    return this.request<UpdateStatus>("/api/system/update/status");
  }

  checkForUpdate(): Promise<UpdateStatus> {
    return this.request<UpdateStatus>("/api/system/update/check", { method: "POST" });
  }

  installUpdate(version: string): Promise<UpdateStatus> {
    return this.request<UpdateStatus>("/api/system/update/install", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ version }),
    });
  }

	async downloadBackup(): Promise<Blob> {
		const headers: Record<string, string> = {};
		if (this.token) headers.Authorization = `Bearer ${this.token}`;
		const response = await this.fetchImpl(`${this.baseUrl}/api/backup`, { credentials: "include", headers });
		if (!response.ok) throw new ArdorApiError(response.status, "backup_export_failed", "Could not create the backup file");
		return response.blob();
	}

	restoreBackup(file: File): Promise<BackupRestoreResult> {
		const body = new FormData();
		body.set("file", file);
		return this.request<BackupRestoreResult>("/api/backup/restore", { method: "POST", body }, null);
	}

  supportsNAMFolders = false;

  async listAssets(kind: AssetKind): Promise<Asset[]> {
    const response = await this.request<{ assets: Asset[]; namFolders?: boolean }>(`/api/assets/${kind}`);
    if (kind === "models") this.supportsNAMFolders = response.namFolders === true;
    return response.assets;
  }

  editModelLibrary(id: string, library: ModelLibraryEdit): Promise<unknown> {
    return this.request(`/api/assets/models/${encodeURIComponent(id)}`, {
      method: "PATCH", headers: { "Content-Type": "application/json" }, body: JSON.stringify({library}),
    });
  }

  uploadAsset(kind: AssetKind, file: File, overwrite: boolean, relativePath?: string): Promise<Asset> {
    const body = new FormData();
    if (kind === "models" && relativePath) {
      // A server that ignores the path must reject the upload instead of choosing another model.
      body.set("file", file, "relative-path-upload");
      body.set("relativePath", relativePath);
    } else {
      body.set("file", file);
    }
    body.set("overwrite", overwrite ? "true" : "false");
    return this.request<Asset>(`/api/assets/${kind}`, { method: "POST", body }, null);
  }

  deleteAsset(kind: AssetKind, assetId: string): Promise<void> {
    return this.request<void>(`/api/assets/${kind}/${encodeURIComponent(assetId)}`, { method: "DELETE" });
  }

  renameAsset(kind: AssetKind, assetId: string, filename: string): Promise<RenameAssetResponse> {
    return this.request<RenameAssetResponse>(`/api/assets/${kind}/${encodeURIComponent(assetId)}`, {
      method: "PATCH",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ filename }),
    });
  }

  async getAssetUsage(): Promise<AssetUsageEntry[]> {
    const response = await this.request<{ usage: AssetUsageEntry[] }>("/api/assets/usage");
    return response.usage;
  }

  async listPresets(): Promise<PresetSlotSummary[]> {
    const response = await this.request<{ presets: PresetSlotSummary[] }>("/api/presets");
    return response.presets;
  }

  getPreset(bank: number, slot: number): Promise<PresetSlot> {
    return this.request<PresetSlot>(`/api/presets/banks/${bank}/slots/${slot}`);
  }

  savePreset(bank: number, slot: number, preset: Preset, revision?: string): Promise<PresetSlot> {
    return this.request<PresetSlot>(`/api/presets/banks/${bank}/slots/${slot}`, {
      method: "PUT",
      headers: { "Content-Type": "application/json", ...(revision ? { "If-Match": `"${revision}"` } : {}) },
      body: JSON.stringify(preset),
    });
  }

  applyPreset(bank: number, slot: number, sceneId?: string, revision?: string): Promise<ApplyPresetResponse> {
    return this.request<ApplyPresetResponse>(`/api/presets/banks/${bank}/slots/${slot}/apply`, {
      method: "POST",
      ...(sceneId || revision ? { headers: { "Content-Type": "application/json" }, body: JSON.stringify({ sceneId, revision }) } : {}),
    });
  }

  getApplyStatus(id: string): Promise<ApplyPresetStatus> {
    return this.request<ApplyPresetStatus>(`/api/runtime/apply/${encodeURIComponent(id)}`);
  }

  recallScene(sceneId: string, generation: number, requestId: string): Promise<RecallSceneResponse> {
    return this.request<RecallSceneResponse>(`/api/runtime/scenes/${encodeURIComponent(sceneId)}/recall`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ generation, requestId }),
    });
  }

  getSceneRecallStatus(generation: number, requestId: string): Promise<SceneRecallStatus> {
    return this.request<SceneRecallStatus>(
      `/api/runtime/scenes/recalls/${encodeURIComponent(requestId)}?generation=${generation}`,
    );
  }

  private async request<T>(
    path: string,
    init: RequestInit = {},
    timeoutMs: number | null = this.timeoutMs,
  ): Promise<T> {
    const headers: Record<string, string> = Object.fromEntries(new Headers(init.headers).entries());
    if (this.token) {
      headers.Authorization = `Bearer ${this.token}`;
    }
    const controller = new AbortController();
    const abortFromCaller = () => controller.abort(init.signal?.reason);
    if (init.signal?.aborted) abortFromCaller();
    else init.signal?.addEventListener("abort", abortFromCaller, { once: true });
    const timeout = timeoutMs === null
      ? undefined
      : globalThis.setTimeout(() => controller.abort(new DOMException("Request timed out", "AbortError")), timeoutMs);

    try {
      const response = await this.fetchImpl(`${this.baseUrl}${path}`, {
        ...init,
        credentials: "include",
        headers,
        signal: controller.signal,
      });
      const body = response.status === 204 ? "" : await response.text();
      if (!response.ok) {
        let parsed: unknown;
        try {
          parsed = body.length > 0 ? JSON.parse(body) : undefined;
        } catch {
          parsed = undefined;
        }
        if (typeof parsed === "object" && parsed !== null) {
          const error = parsed as Record<string, unknown>;
          if (typeof error.error === "string" && typeof error.message === "string") {
            throw new ArdorApiError(response.status, error.error, error.message, error.details);
          }
        }
        throw new ArdorApiError(
          response.status,
          `http_${response.status}`,
          body.trim() || response.statusText || `API request failed with status ${response.status}`,
        );
      }
      if (body.length === 0) return undefined as T;
      return JSON.parse(body) as T;
    } finally {
      if (timeout !== undefined) globalThis.clearTimeout(timeout);
      init.signal?.removeEventListener("abort", abortFromCaller);
    }
  }
}
