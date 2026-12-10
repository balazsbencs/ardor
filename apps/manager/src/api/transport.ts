import type { PreviewConnection } from "./preview";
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

/**
 * The manager UI's device-facing boundary.
 *
 * The local HTTP client is the only implementation today. Keeping the UI
 * coupled to this contract lets a hosted relay transport be added without
 * changing feature components or their state model.
 */
export interface ManagerTransport {
  openPreview?(): Promise<PreviewConnection>;
  getDevice(): Promise<DeviceStatus>;
  getWiFiSettings(): Promise<WiFiSettings>;
  updateWiFiSettings(settings: WiFiSettingsUpdate): Promise<WiFiSettings>;
  getUpdateStatus(): Promise<UpdateStatus>;
  checkForUpdate(): Promise<UpdateStatus>;
  installUpdate(version: string): Promise<UpdateStatus>;
	downloadBackup(): Promise<Blob>;
	restoreBackup(file: File): Promise<BackupRestoreResult>;
  listAssets(kind: AssetKind): Promise<Asset[]>;
  readonly supportsNAMFolders?: boolean;
  editModelLibrary?(id: string, library: ModelLibraryEdit): Promise<unknown>;
  uploadAsset(kind: AssetKind, file: File, overwrite: boolean, relativePath?: string): Promise<Asset>;
  deleteAsset(kind: AssetKind, assetId: string): Promise<void>;
  renameAsset(kind: AssetKind, assetId: string, filename: string): Promise<RenameAssetResponse>;
  /** Optional: the hosted relay does not forward this route yet. */
  getAssetUsage?(): Promise<AssetUsageEntry[]>;
  listPresets(): Promise<PresetSlotSummary[]>;
  getPreset(bank: number, slot: number): Promise<PresetSlot>;
  savePreset(bank: number, slot: number, preset: Preset, revision?: string): Promise<PresetSlot>;
  applyPreset(bank: number, slot: number, sceneId?: string, revision?: string): Promise<ApplyPresetResponse>;
  getApplyStatus?(id: string): Promise<ApplyPresetStatus>;
  recallScene?(sceneId: string, generation: number, requestId: string): Promise<RecallSceneResponse>;
  getSceneRecallStatus?(generation: number, requestId: string): Promise<SceneRecallStatus>;
}
