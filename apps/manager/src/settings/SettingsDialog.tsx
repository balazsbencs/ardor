import * as Dialog from "@radix-ui/react-dialog";
import {
  Check,
  Download,
  Eye,
  EyeOff,
  LogOut,
  Palette,
  RotateCcw,
  RefreshCw,
  Settings,
  ShieldAlert,
  Trash2,
	Upload,
  Wifi,
  X,
} from "lucide-react";
import { useEffect, useRef, useState, type CSSProperties } from "react";

import type { ManagerTransport } from "../api/transport";
import type { UpdateStatus, WiFiSettings } from "../api/types";
import "../app/dialogs.css";
import { Button, IconButton, cx } from "../components/ui";
import { useDeviceSession } from "../connection/deviceSession";
import { localAuthAPI } from "../localAuth/api";
import { isDeviceHostedRuntime } from "../runtime/platform";
import { paletteById, palettes, paletteVariables, type PaletteId } from "../theme/accent";
import { Tag } from "../ui/Tag";
import { updatePhases } from "./OtaUpdateOverlay";
import "./settings.css";

type SettingsSection = "appearance" | "wifi" | "data" | "updates" | "security";

type StatusTone = "line" | "warn" | "danger";

function wifiTone(status?: string): StatusTone {
  return status === "connecting" || status === "restarting" ? "warn" : "line";
}

function updateTone(status?: string): StatusTone {
  if (status === "failed" || status === "rolled_back") return "danger";
  if (status && !["idle", "available", "succeeded"].includes(status)) return "warn";
  return "line";
}

function formatBytes(bytes: number): string {
  return new Intl.NumberFormat(undefined, { style: "unit", unit: "megabyte", maximumFractionDigits: 1 })
    .format(bytes / (1024 * 1024));
}

export function SettingsDialog({
  open,
  onOpenChange,
  palette,
  onPaletteChange,
  onInstallingChange,
}: {
  open: boolean;
  onOpenChange(open: boolean): void;
  palette: PaletteId;
  onPaletteChange(palette: PaletteId): void;
  onInstallingChange?(installing: boolean): void;
}) {
  const session = useDeviceSession();
  const [section, setSection] = useState<SettingsSection>("appearance");
  const [wifi, setWifi] = useState<WiFiSettings>();
  const [ssid, setSSID] = useState("");
  const [country, setCountry] = useState("HU");
  const [password, setPassword] = useState("");
  const [showPassword, setShowPassword] = useState(false);
  const [loading, setLoading] = useState(false);
  const [saving, setSaving] = useState(false);
  const [notice, setNotice] = useState<string>();
  const [error, setError] = useState<string>();
  const [securityBusy, setSecurityBusy] = useState(false);
  const [factoryNotice, setFactoryNotice] = useState<string>();
  const [updateStatus, setUpdateStatus] = useState<UpdateStatus>();
  const [updateBusy, setUpdateBusy] = useState(false);
  const [updateError, setUpdateError] = useState<string>();
  const [installPhase, setInstallPhase] = useState<string>();
  const installing = installPhase !== undefined;
  const installingRef = useRef(false);
  const mountedRef = useRef(true);
  const dialogContent = useRef<HTMLDivElement>(null);
	const [backupBusy, setBackupBusy] = useState<"export" | "restore">();
	const [backupNotice, setBackupNotice] = useState<string>();
	const [backupError, setBackupError] = useState<string>();
	const backupInput = useRef<HTMLInputElement>(null);
  const localDevice = isDeviceHostedRuntime();

  useEffect(() => {
    mountedRef.current = true;
    return () => { mountedRef.current = false; };
  }, []);

  useEffect(() => {
    if (installing) dialogContent.current?.focus();
    onInstallingChange?.(installing);
    return () => { if (installing) onInstallingChange?.(false); };
  }, [installing, onInstallingChange]);

  const wifiAvailable = session.status === "connected"
    && Boolean(session.client)
    && session.device?.capabilities.wifiSettings === true;
  const updateAvailable = session.status === "connected"
    && Boolean(session.client)
    && session.device?.capabilities.softwareUpdate === true;
  const portalStyle = paletteVariables(palette);
	const backupAvailable = session.status === "connected" && Boolean(session.client) && session.device?.capabilities.backup === true;

	const exportBackup = async () => {
		if (!session.client || backupBusy) return;
		setBackupBusy("export"); setBackupError(undefined); setBackupNotice(undefined);
		try {
			const blob = await session.client.downloadBackup();
			const href = URL.createObjectURL(blob);
			const link = document.createElement("a");
			link.href = href;
			link.download = `ardor-backup-${new Date().toISOString().slice(0, 10)}.zip`;
			link.click();
			URL.revokeObjectURL(href);
			setBackupNotice("Backup created. Keep the ZIP file somewhere safe.");
		} catch (reason) { setBackupError(reason instanceof Error ? reason.message : "Could not create the backup."); }
		finally { setBackupBusy(undefined); }
	};

	const restoreBackup = async (file?: File) => {
		if (!file || !session.client || backupBusy) return;
		if (!file.name.toLowerCase().endsWith(".zip")) { setBackupError("Choose an Ardor backup ZIP file."); return; }
		if (!window.confirm("Restore this backup? It will replace every preset, model, cabinet IR, and reverb IR currently on the pedal. Local access and Wi-Fi settings stay unchanged.")) { if (backupInput.current) backupInput.current.value = ""; return; }
		setBackupBusy("restore"); setBackupError(undefined); setBackupNotice(undefined);
		try {
			const result = await session.client.restoreBackup(file);
			await Promise.all([session.refreshAssets(), session.refreshPresets()]);
			setBackupNotice(`Restore complete: ${result.presetCount} presets and ${result.assetCount} assets installed.`);
		} catch (reason) { setBackupError(reason instanceof Error ? reason.message : "Could not restore the backup. Your current data was not changed."); }
		finally { setBackupBusy(undefined); if (backupInput.current) backupInput.current.value = ""; }
	};

  useEffect(() => {
    if (!open || section !== "wifi" || !wifiAvailable || !session.client) return;
    let cancelled = false;
    setLoading(true);
    setError(undefined);
    void session.client.getWiFiSettings()
      .then((settings) => {
        if (cancelled) return;
        setWifi(settings);
        setSSID(settings.ssid ?? "");
        setCountry(settings.country || "HU");
        setPassword("");
      })
      .catch((reason: unknown) => {
        if (!cancelled) setError(reason instanceof Error ? reason.message : "Could not load Wi-Fi settings.");
      })
      .finally(() => {
        if (!cancelled) setLoading(false);
      });
    return () => { cancelled = true; };
  }, [open, section, session.client, wifiAvailable]);

  const monitorUpdate = async (client: ManagerTransport, initial: UpdateStatus) => {
    if (installingRef.current) return;
    installingRef.current = true;
    setUpdateStatus(initial);
    setInstallPhase(updatePhases[initial.state] ?? "Starting the update…");
    let succeeded = false;
    try {
      const reconnectTimeout = 2 * 60_000;
      let deadline = Date.now() + reconnectTimeout;
      while (mountedRef.current && Date.now() < deadline) {
        await new Promise((resolve) => window.setTimeout(resolve, 2_000));
        if (!mountedRef.current) return;
        let status: UpdateStatus;
        try {
          status = await client.getUpdateStatus();
        } catch {
          if (mountedRef.current) setInstallPhase("Waiting for the pedal to reconnect…");
          continue;
        }
        if (!mountedRef.current) return;
        setUpdateStatus(status);
        if (status.state === "failed" || status.state === "rolled_back") return;
        const phase = updatePhases[status.state];
        if (status.state === "succeeded") {
          setInstallPhase("Update complete. Reopening Manager…");
          window.location.reload();
          succeeded = true;
          return;
        }
        setInstallPhase(phase ?? "Update in progress…");
        if (phase) deadline = Date.now() + reconnectTimeout;
      }
      if (mountedRef.current) {
        setUpdateError("Manager could not confirm the update finished. Keep the pedal powered, reconnect, and open Updates again.");
      }
    } finally {
      installingRef.current = false;
      if (!succeeded && mountedRef.current) setInstallPhase(undefined);
    }
  };

  useEffect(() => {
    if (!open || section !== "updates" || !updateAvailable || !session.client) return;
    const client = session.client;
    let cancelled = false;
    setUpdateBusy(true);
    setUpdateError(undefined);
    void client.getUpdateStatus()
      .then((status) => {
        if (cancelled) return;
        setUpdateStatus(status);
        if (updatePhases[status.state]) {
          void monitorUpdate(client, status);
        }
      })
      .catch((reason: unknown) => {
        if (!cancelled) setUpdateError(reason instanceof Error ? reason.message : "Could not read update status.");
      })
      .finally(() => { if (!cancelled) setUpdateBusy(false); });
    return () => { cancelled = true; };
  }, [open, section, session.client, updateAvailable]);

  const saveWiFi = async () => {
    if (!session.client || saving) return;
    setSaving(true);
    setNotice(undefined);
    setError(undefined);
    try {
      const updated = await session.client.updateWiFiSettings({
        ssid: ssid.trim(),
        country: country.trim().toUpperCase(),
        ...(password ? { password } : {}),
      });
      setWifi(updated);
      setPassword("");
      setNotice("Wi-Fi saved. The pedal is reconnecting; this window may briefly lose contact.");
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : "Could not save Wi-Fi settings.");
    } finally {
      setSaving(false);
    }
  };

  const logoutLocal = async () => {
    setSecurityBusy(true);
    try {
      await localAuthAPI.logout();
      window.location.reload();
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : "Could not sign out.");
      setSecurityBusy(false);
    }
  };

  const resetLocal = async () => {
    if (!window.confirm("Reset local access? This removes the local username, password, and every local session. Presets, assets, Wi-Fi, and cloud ownership are preserved.")) return;
    setSecurityBusy(true);
    try {
      await localAuthAPI.resetLocalAccess();
      window.location.reload();
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : "Could not reset local access.");
      setSecurityBusy(false);
    }
  };

  const beginFactoryReset = async () => {
    if (!window.confirm("Request a factory reset? You must approve it physically on the pedal. It will remove all presets, models, cabinet IRs, reverb IRs, Wi-Fi, settings, and local access.")) return;
    setSecurityBusy(true);
    setError(undefined);
    try {
      const reset = await localAuthAPI.beginFactoryReset();
      setFactoryNotice(`Waiting for physical confirmation on the pedal. Request ${reset.resetId.slice(0, 8)} expires in two minutes.`);
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : "Could not request a factory reset.");
    } finally {
      setSecurityBusy(false);
    }
  };

  const checkForUpdate = async () => {
    if (!session.client || updateBusy) return;
    setUpdateBusy(true);
    setUpdateError(undefined);
    try {
      setUpdateStatus(await session.client.checkForUpdate());
    } catch (reason) {
      setUpdateError(reason instanceof Error ? reason.message : "Could not check GitHub Releases.");
    } finally {
      setUpdateBusy(false);
    }
  };

  const installUpdate = async () => {
    const available = updateStatus?.available;
    const client = session.client;
    if (!client || !available || updateBusy || installing || installingRef.current || available.reflashRequired) return;
    if (!window.confirm(`Install Ardor ${available.version}? Audio will mute and Manager will disconnect briefly while the pedal applications restart.`)) return;
    setInstallPhase("Starting the update…");
    setUpdateError(undefined);
    try {
      const started = await client.installUpdate(available.version);
      await monitorUpdate(client, started);
    } catch (reason) {
      if (mountedRef.current) {
        setUpdateError(reason instanceof Error ? reason.message : "Could not start the update.");
        setInstallPhase(undefined);
      }
    }
  };

  return (
    <Dialog.Root open={open} onOpenChange={(next) => { if (!installing) onOpenChange(next); }}>
      <Dialog.Portal>
        <div className="portal-surface" data-palette={palette} style={portalStyle}>
          <Dialog.Overlay className="dlg-scrim" />
          <Dialog.Content
            ref={dialogContent}
            className={installing ? "ota-overlay" : "settings-dialog"}
            onEscapeKeyDown={installing ? (event) => event.preventDefault() : undefined}
            onPointerDownOutside={installing ? (event) => event.preventDefault() : undefined}
            onInteractOutside={installing ? (event) => event.preventDefault() : undefined}
            onKeyDown={installing ? (event) => event.stopPropagation() : undefined}
          >
          {installing ? (
            <div className="ota-overlay__content">
              <Dialog.Title className="ota-overlay__title">Updating Ardor</Dialog.Title>
              <div className="ota-overlay__activity" aria-hidden="true"><span /></div>
              <p className="ota-overlay__phase" role="status">{installPhase}</p>
              <Dialog.Description className="ota-overlay__description">
                Keep the pedal powered. Manager will reopen when the update finishes.
              </Dialog.Description>
            </div>
          ) : <>
          <header className="settings-dialog__header">
            <span className="settings-dialog__mark"><Settings size={18} /></span>
            <div>
              <Dialog.Title className="settings-dialog__title">Settings</Dialog.Title>
              <Dialog.Description>
                Set up the manager and the connected pedal.
              </Dialog.Description>
            </div>
            <Dialog.Close asChild><IconButton label="Close settings"><X size={17} /></IconButton></Dialog.Close>
          </header>

          <div className="settings-dialog__body">
            <nav className="settings-nav" aria-label="Settings sections">
              <button className={cx(section === "appearance" && "is-active")} onClick={() => setSection("appearance")}>
                <Palette size={17} /><span>Appearance</span>
              </button>
              <button className={cx(section === "wifi" && "is-active")} onClick={() => setSection("wifi")}>
                <Wifi size={17} /><span>Wi-Fi</span>
              </button>
			  {localDevice && <button className={cx(section === "data" && "is-active")} onClick={() => setSection("data")}>
				<Download size={17} /><span>Backup</span>
			  </button>}
              {session.device && <button className={cx(section === "updates" && "is-active")} onClick={() => setSection("updates")}>
                <Download size={17} /><span>Updates</span>
              </button>}
              {localDevice && <button className={cx(section === "security" && "is-active")} onClick={() => setSection("security")}>
                <ShieldAlert size={17} /><span>Security</span>
              </button>}
            </nav>

            {section === "appearance" ? (
              <section className="settings-panel" aria-labelledby="appearance-heading">
                <div className="settings-panel__heading">
                  <h2 id="appearance-heading">Panel palette</h2>
                  <p>Slate uses the pedal's Lamp Black values. Ink, Sodium and Nord match the pedal palettes of the same names. The lamp colour marks the live preset and the focused control.</p>
                </div>
                <div className="accent-setting">
                  <div className="accent-preview">
                    <span><Check size={16} /></span>
                    <div>
                      <strong>{paletteById(palette).name}</strong>
                      <small>Every manager panel uses this palette now.</small>
                    </div>
                  </div>
                  <div className="palette-swatches" role="group" aria-label="Panel palette">
                    {palettes.map((choice) => (
                      <button
                        key={choice.id}
                        className={cx(palette === choice.id && "is-active")}
                        style={{ "--swatch-plate": choice.plate, "--swatch-panel": choice.plate2, "--swatch-lamp": choice.lamp } as CSSProperties}
                        aria-label={choice.name}
                        aria-pressed={palette === choice.id}
                        onClick={() => onPaletteChange(choice.id)}
                      >
                        <span aria-hidden="true" />
                        <strong>{choice.name}</strong>
                        {palette === choice.id && <Check size={14} />}
                      </button>
                    ))}
                  </div>
                </div>
              </section>
            ) : section === "wifi" ? (
              <section className="settings-panel" aria-labelledby="wifi-heading">
                <div className="settings-panel__heading settings-panel__heading--with-status">
                  <div>
                    <h2 id="wifi-heading">Wi-Fi</h2>
                    <p>The pedal stores the credentials on its data partition. It never stores them in the system image.</p>
                  </div>
                  {wifi && <Tag tone={wifiTone(wifi.status)}>{wifi.status}</Tag>}
                </div>

                {!wifiAvailable ? (
                  <div className="settings-empty">
                    <Wifi size={24} />
                    <strong>Connect to a pedal first</strong>
                    <p>The manager sends Wi-Fi settings to the pedal. For first setup, use Ethernet or the current Wi-Fi connection.</p>
                  </div>
                ) : loading ? (
                  <div className="settings-empty"><span className="settings-spinner" /><strong>Reading pedal settings…</strong></div>
                ) : (
                  <form className="wifi-form" onSubmit={(event) => { event.preventDefault(); void saveWiFi(); }}>
                    <label>
                      <span>Network name</span>
                      <input
                        autoComplete="off"
                        maxLength={32}
                        required
                        value={ssid}
                        onChange={(event) => setSSID(event.target.value)}
                        placeholder="Wi-Fi network (SSID)"
                      />
                    </label>
                    <label>
                      <span>Password</span>
                      <span className="password-field">
                        <input
                          autoComplete="new-password"
                          minLength={8}
                          type={showPassword ? "text" : "password"}
                          value={password}
                          onChange={(event) => setPassword(event.target.value)}
                          placeholder={wifi?.configured ? "Leave blank to keep current password" : "8 characters minimum"}
                          required={!wifi?.configured}
                        />
                        <IconButton
                          type="button"
                          label={showPassword ? "Hide password" : "Show password"}
                          onClick={() => setShowPassword((current) => !current)}
                        >
                          {showPassword ? <EyeOff size={16} /> : <Eye size={16} />}
                        </IconButton>
                      </span>
                    </label>
                    <label className="wifi-country">
                      <span>Country code</span>
                      <input
                        aria-describedby="country-help"
                        inputMode="text"
                        maxLength={2}
                        minLength={2}
                        pattern="[A-Za-z]{2}"
                        required
                        value={country}
                        onChange={(event) => setCountry(event.target.value.toUpperCase())}
                      />
                      <small id="country-help">Enter the two-letter code for your country, for example HU, DE or US. The pedal uses it to pick legal radio channels.</small>
                    </label>
                    {wifi?.ipAddress && <p className="wifi-address">Pedal address <strong>{wifi.ipAddress}</strong></p>}
                    {error && <div className="settings-message settings-message--error" role="alert">{error}</div>}
                    {notice && <div className="settings-message settings-message--success" role="status">{notice}</div>}
                    <div className="settings-panel__actions">
                      <Button type="submit" variant="primary" disabled={saving}>
                        <Wifi size={16} />{saving ? "Saving…" : wifi?.configured ? "Save & reconnect" : "Connect pedal"}
                      </Button>
                    </div>
                  </form>
                )}
              </section>
            ) : section === "data" ? (
			  <section className="settings-panel" aria-labelledby="backup-heading">
				<div className="settings-panel__heading">
				  <h2 id="backup-heading">Backup & restore</h2>
				  <p>One ZIP file holds all presets, amp models, cabinet IRs and reverb IRs. It never holds Wi-Fi or local access credentials.</p>
				</div>
				{!backupAvailable ? <div className="settings-empty"><Download size={24} /><strong>Connect to a compatible pedal first</strong><p>The pedal creates the backup file. This browser downloads it.</p></div> : <div className="backup-actions">
				  <article><div><Download size={18} /><span><strong>Export everything</strong><small>Downloads a dated ZIP file. The pedal does not change.</small></span></div><Button variant="primary" disabled={Boolean(backupBusy)} onClick={() => void exportBackup()}>{backupBusy === "export" ? "Creating…" : "Download backup"}</Button></article>
				  <article><div><Upload size={18} /><span><strong>Restore from a backup</strong><small>Checks the whole file, then replaces the current presets and assets.</small></span></div><Button variant="quiet" disabled={Boolean(backupBusy)} onClick={() => backupInput.current?.click()}>{backupBusy === "restore" ? "Restoring…" : "Choose backup…"}</Button><input ref={backupInput} className="sr-only" type="file" accept=".zip,application/zip" onChange={(event) => void restoreBackup(event.target.files?.[0])} /></article>
				  {backupError && <div className="settings-message settings-message--error" role="alert">{backupError}</div>}
				  {backupNotice && <div className="settings-message settings-message--success" role="status">{backupNotice}</div>}
				</div>}
			  </section>
			) : section === "updates" ? (
              <section className="settings-panel" aria-labelledby="updates-heading">
                <div className="settings-panel__heading settings-panel__heading--with-status">
                  <div>
                    <h2 id="updates-heading">Device software</h2>
                    <p>Install signed Ardor releases from GitHub. Presets, models, cabinet IRs, reverb IRs, Wi-Fi and local access stay on the pedal.</p>
                  </div>
                  {updateStatus && <Tag tone={updateTone(updateStatus.state)}>{updateStatus.state.replace(/_/g, " ")}</Tag>}
                </div>
                {!updateAvailable ? (
                  <div className="settings-empty">
                    <Download size={24} />
                    <strong>Updates require a bootstrap image</strong>
                    <p>This pedal does not support signed updates. Flash an Ardor image with update support, then install releases here.</p>
                  </div>
                ) : updateBusy && !updateStatus ? (
                  <div className="settings-empty"><span className="settings-spinner" /><strong>Reading device software…</strong></div>
                ) : (
                  <div className="update-overview">
                    <dl className="update-versions">
                      <div><dt>Installed</dt><dd>{updateStatus?.installedVersion ?? session.device?.softwareVersion ?? "Unknown"}</dd></div>
                      <div><dt>Base image</dt><dd>{updateStatus?.baseVersion ?? session.device?.baseSystemVersion ?? "Unknown"}</dd></div>
                    </dl>
                    {updateStatus?.available ? (
                      <div className="update-release">
                        <div>
                          <strong>Ardor {updateStatus.available.version}{updateStatus.available.prerelease ? " Beta" : ""}</strong>
                          <span>{formatBytes(updateStatus.available.bundleSize)}</span>
                        </div>
                        {updateStatus.available.reflashRequired ? (
                          <p>{updateStatus.available.incompatibility ?? "This release changes the base system and must be flashed to the SD card."}</p>
                        ) : (
                          <p>The signed bundle fits this pedal. It is ready to install.</p>
                        )}
                        <a href={updateStatus.available.releaseUrl} target="_blank" rel="noreferrer">Read release notes</a>
                      </div>
                    ) : updateStatus?.checkedAt ? (
                      <p className="update-current"><Check size={16} />This pedal has the newest compatible release.</p>
                    ) : (
                      <p className="update-current">Check GitHub Releases when you want to update. Nothing installs by itself.</p>
                    )}
                    {updateStatus && updatePhases[updateStatus.state] && (
                      <div className="update-progress" role="status"><span className="settings-spinner" /><div><strong>Update in progress</strong><small>Keep the pedal powered. The manager can disconnect during the restart.</small></div></div>
                    )}
                    {(updateError || updateStatus?.errorMessage) && <div className="settings-message settings-message--error" role="alert">{updateError ?? updateStatus?.errorMessage}</div>}
                    <div className="settings-panel__actions update-actions">
                      <Button variant="quiet" disabled={updateBusy} onClick={() => void checkForUpdate()}><RefreshCw size={15} />{updateBusy ? "Checking…" : "Check again"}</Button>
                      {updateStatus?.available && !updateStatus.available.reflashRequired && <Button variant="primary" disabled={updateBusy || updateStatus.state !== "available"} onClick={() => void installUpdate()}><Download size={15} />Install & restart</Button>}
                    </div>
                  </div>
                )}
              </section>
            ) : (
              <section className="settings-panel" aria-labelledby="security-heading">
                <div className="settings-panel__heading">
                  <h2 id="security-heading">Security & reset</h2>
                  <p>Local credentials differ from the hosted Ardor account. Use this direct connection on a trusted network only.</p>
                </div>
                {error && <div className="settings-message settings-message--error" role="alert">{error}</div>}
                {factoryNotice && <div className="settings-message settings-message--success" role="status">{factoryNotice}</div>}
                <div className="security-actions">
                  <article><div><LogOut size={18} /><span><strong>Sign out this browser</strong><small>Ends only the current local session.</small></span></div><Button variant="quiet" disabled={securityBusy} onClick={() => void logoutLocal()}>Sign out</Button></article>
                  <article><div><RotateCcw size={18} /><span><strong>Reset local access</strong><small>Removes the local account and all sessions. Sounds and network settings stay.</small></span></div><Button variant="danger" disabled={securityBusy} onClick={() => void resetLocal()}>Reset access</Button></article>
                  <article className="security-actions__factory"><div><Trash2 size={18} /><span><strong>Factory reset</strong><small>Erases all user content and Wi-Fi. You confirm on the pedal.</small></span></div><Button variant="danger" disabled={securityBusy || Boolean(factoryNotice)} onClick={() => void beginFactoryReset()}>Factory reset…</Button></article>
                </div>
              </section>
            )}
          </div>
          </>}
          </Dialog.Content>
        </div>
      </Dialog.Portal>
    </Dialog.Root>
  );
}
