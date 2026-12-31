export type AssetKind = "models" | "irs" | "reverb-irs";

export type DeviceStatus = {
  deviceName: string;
  apiVersion: string;
  softwareVersion?: string;
  buildCommit?: string;
  baseSystemVersion?: string;
  updaterVersion?: string;
  authEnabled: boolean;
  localAuthState?: "disabled" | "setup_required" | "login_required" | "authenticated";
  dataRootWritable: boolean;
  maxBanks: 100;
  slotsPerBank: 4;
  supportedPresetVersion: 1 | 2 | 3 | 4;
  active?: {
    bank: number;
    slot: number;
    name?: string;
    generation?: number;
    liveSceneId?: string;
    liveSceneIndex?: number;
    revision?: string;
    storedRevisionMatches?: boolean;
    activationId?: string;
    liveParameterPreview?: boolean;
    previewActive?: boolean;
    sceneRecallBlocked?: string;
    destinationSceneId?: string;
    sceneTransitioning?: boolean;
    sceneTransitionPercent?: number;
    sceneAltered?: boolean;
  };
  capabilities: {
    modelUpload: boolean;
    irUpload: boolean;
    assetRename?: boolean;
    presetRead: boolean;
    presetWrite: boolean;
    presetApply: boolean;
    wifiSettings?: boolean;
    softwareUpdate?: boolean;
    tone3000?: boolean;
	backup?: boolean;
    sceneRecall?: boolean;
    sceneTelemetry?: boolean;
  };
};

export type BackupRestoreResult = { assetCount: number; presetCount: number };

export type UpdateSelection = {
  version: string;
  tag: string;
  releaseUrl: string;
  releaseNotes?: string;
  prerelease?: boolean;
  bundleSize: number;
  reflashRequired: boolean;
  incompatibility?: string;
};

export type UpdateStatus = {
  state: "idle" | "checking" | "available" | "downloading" | "verifying" | "staged" | "restarting" | "validating" | "succeeded" | "rolled_back" | "failed" | string;
  enabled: boolean;
  installedVersion: string;
  baseVersion: string;
  updaterVersion: string;
  checkedAt?: string;
  available?: UpdateSelection;
  errorCode?: string;
  errorMessage?: string;
};

export type WiFiSettings = {
  configured: boolean;
  ssid?: string;
  country: string;
  status: "connected" | "connecting" | "disconnected" | "restarting" | string;
  ipAddress?: string;
};

export type WiFiSettingsUpdate = {
  ssid: string;
  password?: string;
  country: string;
};

export type NAMParameter = {
  name: string; min: number; max: number; default: number;
  type: "continuous" | "switch"; enum_names?: string[];
};
export type NAMInfo = {
  architecture: string; version: string; gearType: "amp" | "pedal";
  parameters?: NAMParameter[]; slimmable?: boolean; supported: boolean; error?: string;
};

export type ModelLibraryEdit = { revision?: number; displayName?: string; favorite?: boolean; move?: -1 | 1 };

export type Asset = {
  displayName?: string;
  favoriteRank?: number;
  libraryEditable?: boolean;
  libraryRevision?: number;
  id: string;
  kind: "model" | "ir";
  filename: string;
  path: string;
  sizeBytes: number;
  nam?: NAMInfo;
};

export type RenameAssetResponse = {
  asset: Asset;
  updatedPresetCount: number;
};

export type PresetBlock = {
  id: string;
  type: string;
  enabled: boolean;
  sceneBypass?: "cut" | "letRing";
  asset: string;
  params: Record<string, unknown>;
  lanes?: {
    left: { blocks: PresetBlock[] };
    right: { blocks: PresetBlock[] };
  };
  [key: string]: unknown;
};

export type WdwLane = {
  blocks: PresetBlock[];
  levelDb: number;
  /** Dry-only whole-lane pan. Wet remains a stereo pair and uses width. */
  pan?: number;
  /** Wet-only stereo width. Dry width is fixed at 1. */
  width?: number;
  enabled: boolean;
};

export type WdwRouting = {
  dry: WdwLane;
  wet: WdwLane;
};

export type PresetSceneTarget =
  | { target: "inputGainDb"; value: number }
  | { target: "parameter"; blockId: string; parameter: string; value: number }
  | { target: "blockEnabled"; blockId: string; value: boolean }
  | { target: "wdwLane"; lane: "dry" | "wet"; parameter: "levelDb" | "pan" | "width" | "enabled"; value: number | boolean };

export type PresetScene = {
  id: string;
  name: string;
  enterTimeMs: number;
  outputTrimDb: number;
  targets: PresetSceneTarget[];
};

export type PresetSceneSet = {
  defaultSceneId: string;
  openIn: "presets" | "scenes";
  scenes: [PresetScene, PresetScene, PresetScene, PresetScene];
};

export type Preset = {
  version: 1 | 2 | 3 | 4;
  name: string;
  routing: "serial" | "wdw";
  global: {
    inputGainDb: number;
    outputGainDb: number;
    safetyLimitDb: number;
    [key: string]: unknown;
  };
  expression?: {
    blockId: string;
    parameter: string;
    minimum: number;
    maximum: number;
    inverted: boolean;
  };
  midiMappings?: Array<{
    channel: number;
    controlChange: number;
    mode: "continuous" | "toggle";
    actions: Array<{
      target: "parameter" | "blockEnabled";
      blockId: string;
      parameter?: string;
      value1: number;
      value2: number;
    }>;
  }>;
  sceneMidiMappings?: Array<{
    channel: number;
    controlChange: number;
    action: "selectScene" | "sceneNumber" | "showPresets" | "showScenes";
    sceneId?: string;
  }>;
  blocks: PresetBlock[];
  wdw?: WdwRouting;
  sceneSet?: PresetSceneSet;
  [key: string]: unknown;
};

export type PresetSlotSummary = {
  bank: number;
  slot: number;
  exists: boolean;
  name?: string;
  unsupportedBlockCount?: number;
  missingAssetCount?: number;
};

export type PresetSlot = {
  bank: number;
  slot: number;
  preset: Preset;
  revision?: string;
};

export type ApplyPresetResponse = {
  accepted: boolean;
  id?: string;
  state?: "pending" | "applied" | "rejected" | "superseded";
  bank: number;
  slot: number;
  message?: string;
  generation?: number;
};

export type ApplyPresetStatus = {
  id: string;
  state: "pending" | "applied" | "rejected" | "superseded";
  bank: number;
  slot: number;
  message?: string;
  updatedAt?: string;
};

export type RecallSceneResponse = {
  accepted: boolean;
  generation: number;
  state?: SceneRecallStatus["state"];
  message?: string;
  sceneId: string;
  requestId: string;
};

export type SceneRecallStatus = {
  requestId: string;
  sceneId: string;
  state: "queued" | "applied" | "rejected" | "superseded";
  message?: string;
};

export type AssetUse = { bank: number; slot: number; name?: string };
export type AssetUsageEntry = { path: string; presets: AssetUse[] };
