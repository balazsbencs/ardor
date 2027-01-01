package server

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"io/fs"
	"log"
	"mime"
	"net"
	"net/http"
	"net/url"
	"os"
	"os/exec"
	"path"
	"slices"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"

	"ardor.local/managerd/internal/assets"
	backupstore "ardor.local/managerd/internal/backup"
	"ardor.local/managerd/internal/config"
	"ardor.local/managerd/internal/localauth"
	"ardor.local/managerd/internal/presets"
	resetmanager "ardor.local/managerd/internal/reset"
	"ardor.local/managerd/internal/runtimecontrol"
	"ardor.local/managerd/internal/update"
	"ardor.local/managerd/internal/upload"
	"ardor.local/managerd/internal/webui"
	"ardor.local/managerd/internal/wifi"
)

type errorResponse struct {
	Error   string         `json:"error"`
	Message string         `json:"message"`
	Details map[string]any `json:"details,omitempty"`
}

func New(cfg config.Config) http.Handler {
	handler, err := Build(context.Background(), cfg, webui.Files())
	if err != nil {
		panic(err)
	}
	return handler
}

func NewWithWebUI(cfg config.Config, webFiles fs.FS) http.Handler {
	handler, err := Build(context.Background(), cfg, webFiles)
	if err != nil {
		panic(err)
	}
	return handler
}

func Build(ctx context.Context, cfg config.Config, webFiles fs.FS) (http.Handler, error) {
	mux := http.NewServeMux()
	assetStore := assets.NewStore(cfg.DataRoot)
	presetStore := presets.NewStore(cfg.DataRoot)
	runtimeStore := runtimecontrol.NewStore(cfg.ResolvedRuntimeDir())
	wifiStore := wifi.NewStore(cfg.DataRoot, cfg.WiFiInterface, cfg.WiFiControlScript)
	updateManager := update.NewManager(update.ManagerConfig{
		DataRoot: cfg.DataRoot, PublicKeyPath: cfg.UpdatePublicKey,
		InstalledVersion: versionOrDefault(cfg.SoftwareVersion),
		BaseVersion:      versionOrDefault(cfg.BaseSystemVersion), SystemRoot: cfg.SystemRoot,
		UpdaterExecutable: cfg.UpdaterExecutable,
	})
	var authStore *localauth.Store
	var resets *resetmanager.Manager
	authFailures := newAuthFailureLimiter(5, time.Minute)
	if cfg.AuthEnabled {
		var err error
		authStore, err = localauth.New(cfg.DataRoot)
		if err != nil {
			return nil, fmt.Errorf("initialize local authentication: %w", err)
		}
		resets, err = resetmanager.New(cfg.DataRoot, authStore)
		if err != nil {
			return nil, fmt.Errorf("recover reset state: %w", err)
		}
		go resets.Run(ctx)
	}
	localTone3000, err := newLocalTone3000(cfg)
	if err != nil {
		return nil, fmt.Errorf("configure TONE3000: %w", err)
	}

	mux.HandleFunc("GET /api/auth/status", func(w http.ResponseWriter, r *http.Request) {
		if !cfg.AuthEnabled {
			writeJSON(w, http.StatusOK, map[string]any{"state": "disabled", "insecureTransport": true})
			return
		}
		if authStore.SetupRequired() {
			_ = authStore.EnsureSetupCode(time.Now().UTC())
			writeJSON(w, http.StatusOK, map[string]any{"state": "setup_required", "insecureTransport": true})
			return
		}
		if account, ok := authenticateRequest(r, authStore); ok {
			writeJSON(w, http.StatusOK, map[string]any{"state": "authenticated", "account": account, "insecureTransport": true})
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"state": "login_required", "insecureTransport": true})
	})

	mux.HandleFunc("POST /api/auth/setup", func(w http.ResponseWriter, r *http.Request) {
		if !cfg.AuthEnabled || !requireLocalOrigin(w, r) {
			return
		}
		client := requestClient(r)
		if authFailures.blocked(client, time.Now()) {
			w.Header().Set("Retry-After", "60")
			writeError(w, http.StatusTooManyRequests, "too_many_attempts", "Too many failed local authentication attempts; try again in one minute")
			return
		}
		var body struct {
			SetupCode string `json:"setupCode"`
			Username  string `json:"username"`
			Password  string `json:"password"`
		}
		if !decodeLocalJSON(w, r, &body, 8<<10) {
			return
		}
		account, token, err := authStore.Setup(body.SetupCode, body.Username, body.Password, time.Now().UTC())
		if err != nil {
			authFailures.recordFailure(client, time.Now())
			status, code := http.StatusBadRequest, "local_setup_failed"
			if errors.Is(err, localauth.ErrAlreadySetup) {
				status, code = http.StatusConflict, "already_setup"
			}
			writeError(w, status, code, err.Error())
			return
		}
		authFailures.clear(client)
		setLocalSessionCookie(w, token)
		writeLocalAuthResult(w, r, http.StatusCreated, account, token)
	})

	mux.HandleFunc("POST /api/auth/login", func(w http.ResponseWriter, r *http.Request) {
		if !cfg.AuthEnabled || !requireLocalOrigin(w, r) {
			return
		}
		client := requestClient(r)
		if authFailures.blocked(client, time.Now()) {
			w.Header().Set("Retry-After", "60")
			writeError(w, http.StatusTooManyRequests, "too_many_attempts", "Too many failed local authentication attempts; try again in one minute")
			return
		}
		var body struct {
			Username string `json:"username"`
			Password string `json:"password"`
		}
		if !decodeLocalJSON(w, r, &body, 8<<10) {
			return
		}
		account, token, err := authStore.Login(body.Username, body.Password, time.Now().UTC())
		if err != nil {
			authFailures.recordFailure(client, time.Now())
			writeError(w, http.StatusUnauthorized, "invalid_credentials", "Username or password is incorrect")
			return
		}
		authFailures.clear(client)
		setLocalSessionCookie(w, token)
		writeLocalAuthResult(w, r, http.StatusOK, account, token)
	})

	mux.HandleFunc("POST /api/auth/logout", func(w http.ResponseWriter, r *http.Request) {
		if !cfg.AuthEnabled || !requireLocalOrigin(w, r) {
			return
		}
		if token, ok := localSessionToken(r); ok {
			authStore.Logout(token)
		}
		clearLocalSessionCookie(w)
		w.WriteHeader(http.StatusNoContent)
	})

	mux.HandleFunc("POST /api/auth/reset-local-access", func(w http.ResponseWriter, r *http.Request) {
		if !cfg.AuthEnabled || !requireLocalOrigin(w, r) || !authorized(w, r, cfg, authStore) {
			return
		}
		if err := resets.ResetLocalAccess(time.Now().UTC()); err != nil {
			writeError(w, http.StatusConflict, "reset_failed", err.Error())
			return
		}
		clearLocalSessionCookie(w)
		w.WriteHeader(http.StatusNoContent)
	})

	mux.HandleFunc("POST /api/reset/factory", func(w http.ResponseWriter, r *http.Request) {
		if !cfg.AuthEnabled || !requireLocalOrigin(w, r) || !authorized(w, r, cfg, authStore) {
			return
		}
		status, err := resets.BeginFactoryReset(time.Now().UTC())
		if err != nil && !errors.Is(err, resetmanager.ErrResetPending) {
			writeError(w, http.StatusInternalServerError, "factory_reset_failed", err.Error())
			return
		}
		writeJSON(w, http.StatusAccepted, status)
	})

	mux.HandleFunc("GET /api/reset/factory/{resetId}", func(w http.ResponseWriter, r *http.Request) {
		if !cfg.AuthEnabled || !authorized(w, r, cfg, authStore) {
			return
		}
		status, ok := resets.Status(r.PathValue("resetId"), time.Now().UTC())
		if !ok {
			writeError(w, http.StatusNotFound, "reset_not_found", "Factory reset was not found")
			return
		}
		writeJSON(w, http.StatusOK, status)
	})

	mux.HandleFunc("GET /api/device", func(w http.ResponseWriter, r *http.Request) {
		authState := "disabled"
		if cfg.AuthEnabled {
			authState = "login_required"
			if authStore.SetupRequired() {
				authState = "setup_required"
			} else if _, ok := authenticateRequest(r, authStore); ok {
				authState = "authenticated"
			}
		}
		status := map[string]any{
			"deviceName":             "Ardor Pedal",
			"apiVersion":             "0.1.0",
			"softwareVersion":        versionOrDefault(cfg.SoftwareVersion),
			"buildCommit":            stringOrDefault(cfg.BuildCommit, "unknown"),
			"baseSystemVersion":      versionOrDefault(cfg.BaseSystemVersion),
			"updaterVersion":         versionOrDefault(cfg.UpdaterVersion),
			"authEnabled":            cfg.AuthEnabled,
			"localAuthState":         authState,
			"dataRootWritable":       true,
			"maxBanks":               100,
			"slotsPerBank":           4,
			"supportedPresetVersion": 4,
			"capabilities": map[string]bool{
				"modelUpload": true, "irUpload": true, "presetRead": true,
				"presetWrite": true, "presetApply": true, "assetRename": true,
				"wifiSettings": true, "softwareUpdate": updateManager.Status().Enabled,
				"tone3000": localTone3000 != nil,
				"backup":   true, "sceneRecall": true, "sceneTelemetry": true,
			},
		}
		if active, err := runtimeStore.ReadActivePreset(); err == nil {
			active.StoredRevisionMatches = false
			if stored, loadErr := presetStore.Load(active.Bank, active.Slot); loadErr == nil {
				active.StoredRevisionMatches = !active.PreviewActive && active.Revision != "" && active.Revision == stored.Revision
			}
			active.SceneRecalls = nil
			status["active"] = active
		}
		writeJSON(w, http.StatusOK, status)
	})

	mux.HandleFunc("POST /api/integrations/tone3000/selections", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		if localTone3000 == nil {
			writeError(w, http.StatusNotImplemented, "tone3000_not_configured", "TONE3000 is not configured on this device")
			return
		}
		if !decodeLocalJSON(w, r, &struct{}{}, 1024) {
			return
		}
		flow, authorizeURL, err := localTone3000.start()
		if err != nil {
			writeError(w, http.StatusConflict, "tone3000_unavailable", err.Error())
			return
		}
		writeJSON(w, http.StatusCreated, map[string]any{"flowId": flow.id, "authorizeUrl": authorizeURL, "expiresAt": flow.expiresAt})
	})

	mux.HandleFunc("GET /api/integrations/tone3000/callback", func(w http.ResponseWriter, r *http.Request) {
		if localTone3000 == nil {
			writeTone3000Callback(w, false, "TONE3000 is not configured on this device.")
			return
		}
		flow := localTone3000.complete(r)
		if flow == nil {
			writeTone3000Callback(w, false, "This selection is invalid or expired.")
			return
		}
		if flow.status == "ready" {
			writeTone3000Callback(w, true, "Your tone is ready in Ardor.")
			return
		}
		writeTone3000Callback(w, false, flow.errorMessage)
	})

	mux.HandleFunc("GET /api/integrations/tone3000/selections/{flowId}", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		if localTone3000 == nil {
			writeError(w, http.StatusNotImplemented, "tone3000_not_configured", "TONE3000 is not configured on this device")
			return
		}
		flow := localTone3000.snapshot(r.PathValue("flowId"))
		if flow == nil {
			writeError(w, http.StatusNotFound, "selection_not_found", "TONE3000 selection was not found")
			return
		}
		response := map[string]any{"flowId": flow.id, "status": flow.status, "expiresAt": flow.expiresAt}
		if flow.errorMessage != "" {
			response["message"] = flow.errorMessage
		}
		if flow.status == "ready" {
			models := make([]map[string]any, 0, len(flow.models))
			for _, model := range flow.models {
				models = append(models, map[string]any{"id": model.ID, "name": model.Name, "size": model.Size, "tone_id": model.ToneID, "architecture_version": model.ArchitectureVersion})
			}
			response["selection"] = map[string]any{"tone": flow.tone, "models": models}
		}
		writeJSON(w, http.StatusOK, response)
	})

	mux.HandleFunc("POST /api/integrations/tone3000/selections/{flowId}/install", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		if localTone3000 == nil {
			writeError(w, http.StatusNotImplemented, "tone3000_not_configured", "TONE3000 is not configured on this device")
			return
		}
		var body struct {
			ModelID int64 `json:"modelId"`
		}
		if !decodeLocalJSON(w, r, &body, 1024) {
			return
		}
		info, err := localTone3000.install(r.Context(), r.PathValue("flowId"), body.ModelID, assetStore, runtimeStore)
		if err != nil {
			writeError(w, http.StatusBadGateway, "tone3000_install_failed", err.Error())
			return
		}
		writeJSON(w, http.StatusCreated, info)
	})

	mux.HandleFunc("GET /api/system/update/status", func(w http.ResponseWriter, r *http.Request) {
		if !authorizedUpdateClient(w, r, cfg, authStore) {
			return
		}
		writeJSON(w, http.StatusOK, update.PublicStatus(updateManager.Status()))
	})

	mux.HandleFunc("POST /api/system/update/check", func(w http.ResponseWriter, r *http.Request) {
		if !authorizedUpdateClient(w, r, cfg, authStore) {
			return
		}
		status, err := updateManager.Check(r.Context())
		if err != nil {
			writeJSON(w, http.StatusBadGateway, update.PublicStatus(status))
			return
		}
		writeJSON(w, http.StatusOK, update.PublicStatus(status))
	})

	mux.HandleFunc("POST /api/system/update/install", func(w http.ResponseWriter, r *http.Request) {
		if !authorizedUpdateClient(w, r, cfg, authStore) {
			return
		}
		var body struct {
			Version string `json:"version"`
		}
		if !decodeLocalJSON(w, r, &body, 4<<10) {
			return
		}
		status, launch, err := updateManager.PrepareInstall(body.Version)
		if err != nil {
			writeError(w, http.StatusConflict, "update_install_rejected", err.Error())
			return
		}
		writeJSON(w, http.StatusAccepted, update.PublicStatus(status))
		go func() {
			time.Sleep(250 * time.Millisecond)
			if err := launch(); err != nil {
				log.Printf("start OTA updater: %v", err)
			}
		}()
	})

	mux.HandleFunc("PUT /api/system/update/beta", func(w http.ResponseWriter, r *http.Request) {
		if !requireDeviceUI(w, r) {
			return
		}
		var body struct {
			Enabled *bool `json:"enabled"`
		}
		if !decodeLocalJSON(w, r, &body, 4<<10) {
			return
		}
		if body.Enabled == nil {
			writeError(w, http.StatusBadRequest, "invalid_beta_preference", "The enabled field is required")
			return
		}
		status, err := updateManager.SetBetaEnabled(*body.Enabled)
		if err != nil {
			writeError(w, http.StatusConflict, "beta_preference_failed", err.Error())
			return
		}
		writeJSON(w, http.StatusOK, update.PublicStatus(status))
	})

	mux.HandleFunc("POST /api/system/reboot", func(w http.ResponseWriter, r *http.Request) {
		if !requireDeviceUI(w, r) {
			return
		}
		if cfg.RebootExecutable == "" {
			writeError(w, http.StatusServiceUnavailable, "reboot_unavailable", "Reboot is unavailable on this system")
			return
		}
		var commandErr error
		status, err := updateManager.Reboot(func() error {
			ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
			defer cancel()
			commandErr = exec.CommandContext(ctx, cfg.RebootExecutable).Run()
			return commandErr
		})
		if commandErr != nil {
			log.Printf("reboot device: %v", commandErr)
			writeError(w, http.StatusInternalServerError, "reboot_failed", "Could not reboot the pedal")
			return
		}
		if err != nil {
			writeError(w, http.StatusConflict, "reboot_rejected", err.Error())
			return
		}
		writeJSON(w, http.StatusAccepted, update.PublicStatus(status))
	})

	mux.HandleFunc("GET /api/settings/wifi", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		settings, err := wifiStore.Get()
		if err != nil {
			writeError(w, http.StatusInternalServerError, "wifi_settings_failed", err.Error())
			return
		}
		writeJSON(w, http.StatusOK, settings)
	})

	mux.HandleFunc("PUT /api/settings/wifi", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		var update wifi.Update
		decoder := json.NewDecoder(http.MaxBytesReader(w, r.Body, 8<<10))
		decoder.DisallowUnknownFields()
		if err := decoder.Decode(&update); err != nil {
			writeError(w, http.StatusBadRequest, "invalid_wifi_settings", err.Error())
			return
		}
		settings, err := wifiStore.Save(update)
		if err != nil {
			writeError(w, http.StatusBadRequest, "invalid_wifi_settings", err.Error())
			return
		}
		writeJSON(w, http.StatusAccepted, settings)
		go func() {
			time.Sleep(750 * time.Millisecond)
			if err := wifiStore.Restart(); err != nil {
				log.Printf("restart Wi-Fi after settings update: %v", err)
			}
		}()
	})

	mux.HandleFunc("GET /api/settings/wifi/scan", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		networks, err := wifiStore.Scan()
		if err != nil {
			writeError(w, http.StatusInternalServerError, "wifi_scan_failed", err.Error())
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"networks": networks})
	})

	mux.HandleFunc("POST /api/settings/wifi/reconnect", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		settings, err := wifiStore.Get()
		if err != nil {
			writeError(w, http.StatusInternalServerError, "wifi_settings_failed", err.Error())
			return
		}
		settings.Status = "connecting"
		writeJSON(w, http.StatusAccepted, settings)
		go func() {
			if err := wifiStore.Restart(); err != nil {
				log.Printf("reconnect Wi-Fi: %v", err)
			}
		}()
	})

	mux.HandleFunc("DELETE /api/settings/wifi", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		settings, err := wifiStore.Forget()
		if err != nil {
			writeError(w, http.StatusInternalServerError, "wifi_forget_failed", err.Error())
			return
		}
		writeJSON(w, http.StatusAccepted, settings)
		go func() {
			time.Sleep(250 * time.Millisecond)
			if err := wifiStore.Restart(); err != nil {
				log.Printf("restart Wi-Fi after forget: %v", err)
			}
		}()
	})

	mux.HandleFunc("GET /api/assets/usage", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		usage, err := presetStore.AssetUsage()
		if err != nil {
			writeError(w, http.StatusInternalServerError, "asset_usage_failed", err.Error())
			return
		}
		type entry struct {
			Path    string             `json:"path"`
			Presets []presets.AssetUse `json:"presets"`
		}
		entries := make([]entry, 0, len(usage))
		for path, uses := range usage {
			entries = append(entries, entry{Path: path, Presets: uses})
		}
		sort.Slice(entries, func(i, j int) bool { return entries[i].Path < entries[j].Path })
		writeJSON(w, http.StatusOK, map[string]any{"usage": entries})
	})

	mux.HandleFunc("GET /api/assets/{kind}", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		kind, ok := assetKindFromPath(r.PathValue("kind"))
		if !ok {
			writeError(w, http.StatusNotFound, "not_found", "asset kind not found")
			return
		}
		items, err := assetStore.List(kind)
		if err != nil {
			writeError(w, http.StatusInternalServerError, "asset_list_failed", err.Error())
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"assets": items, "namFolders": kind == assets.KindModel})
	})

	mux.HandleFunc("POST /api/assets/{kind}", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		kind, ok := assetKindFromPath(r.PathValue("kind"))
		if !ok {
			writeError(w, http.StatusNotFound, "not_found", "asset kind not found")
			return
		}
		form, err := upload.Receive(w, r, cfg.DataRoot, maxAssetBytes)
		if errors.Is(err, upload.ErrMissingFile) {
			writeError(w, http.StatusBadRequest, "missing_file", err.Error())
			return
		}
		if err != nil {
			writeUploadError(w, "asset_upload_failed", err)
			return
		}
		defer closeUpload(form)
		// Match Request.FormValue precedence without parsing the upload again.
		query := r.URL.Query()
		option := func(key string) string {
			if query.Has(key) {
				return query.Get(key)
			}
			return form.Value(key)
		}
		overwrite := option("overwrite") == "true"
		var info assets.Info
		if id := option("relativePath"); kind == assets.KindModel && id != "" {
			info, err = assetStore.SaveModelPath(id, form.File, overwrite)
		} else {
			info, err = assetStore.Save(kind, form.Filename, form.File, overwrite)
		}
		if err != nil {
			status := http.StatusBadRequest
			code := "asset_upload_failed"
			if errors.Is(err, assets.ErrExists) {
				status = http.StatusConflict
				code = "asset_exists"
			}
			writeError(w, status, code, err.Error())
			return
		}
		if err := runtimeStore.QueueAssetReload(); err != nil {
			// The asset is already durable and listed by the API. Keep the upload
			// successful, but make a missed runtime refresh diagnosable on-device.
			log.Printf("queue asset reload: %v", err)
		}
		writeJSON(w, http.StatusCreated, info)
	})

	mux.HandleFunc("DELETE /api/assets/{kind}/{assetId}", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		kind, ok := assetKindFromPath(r.PathValue("kind"))
		if !ok {
			writeError(w, http.StatusNotFound, "not_found", "asset kind not found")
			return
		}
		if err := assetStore.Delete(kind, r.PathValue("assetId")); err != nil {
			writeError(w, http.StatusNotFound, "asset_delete_failed", err.Error())
			return
		}
		_ = runtimeStore.QueueAssetReload()
		w.WriteHeader(http.StatusNoContent)
	})

	mux.HandleFunc("PATCH /api/assets/{kind}/{assetId}", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		kind, ok := assetKindFromPath(r.PathValue("kind"))
		if !ok {
			writeError(w, http.StatusNotFound, "not_found", "asset kind not found")
			return
		}
		var body struct {
			Filename string           `json:"filename"`
			Library  assets.ModelEdit `json:"library,omitempty"`
		}
		if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 8<<10)).Decode(&body); err != nil {
			writeError(w, http.StatusBadRequest, "invalid_rename", "request body must contain a filename")
			return
		}
		oldID := r.PathValue("assetId")
		if body.Library.Present() {
			if err := assetStore.EditModel(kind, oldID, body.Library); err != nil {
				if errors.Is(err, assets.ErrLibraryRevision) {
					writeError(w, http.StatusConflict, "asset_library_conflict", err.Error())
				} else {
					writeError(w, http.StatusBadRequest, "asset_library_edit_failed", err.Error())
				}
				return
			}
			_ = runtimeStore.QueueAssetReload()
			writeJSON(w, http.StatusOK, map[string]any{"updated": true})
			return
		}
		oldPath := assetRelativePath(kind, oldID)
		info, err := assetStore.Rename(kind, oldID, body.Filename)
		if err != nil {
			status := http.StatusBadRequest
			code := "asset_rename_failed"
			if errors.Is(err, assets.ErrExists) {
				status, code = http.StatusConflict, "asset_exists"
			} else if errors.Is(err, os.ErrNotExist) {
				status, code = http.StatusNotFound, "asset_not_found"
			}
			writeError(w, status, code, err.Error())
			return
		}
		updated, err := presetStore.ReplaceAssetReferences(oldPath, info.Path)
		if err != nil {
			writeError(w, http.StatusInternalServerError, "asset_reference_update_failed", err.Error())
			return
		}
		if err := runtimeStore.QueueAssetReload(); err != nil {
			log.Printf("queue asset reload: %v", err)
		}
		writeJSON(w, http.StatusOK, map[string]any{"asset": info, "updatedPresetCount": updated})
	})

	mux.HandleFunc("GET /api/presets", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		items, err := presetStore.List()
		if err != nil {
			writeError(w, http.StatusInternalServerError, "preset_list_failed", err.Error())
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"presets": items})
	})

	mux.HandleFunc("GET /api/backup", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		filename := "ardor-backup-" + time.Now().UTC().Format("2006-01-02") + ".zip"
		w.Header().Set("Content-Type", "application/zip")
		w.Header().Set("Content-Disposition", `attachment; filename="`+filename+`"`)
		w.Header().Set("Cache-Control", "no-store")
		if _, err := backupstore.Export(cfg.DataRoot, w, time.Now()); err != nil {
			log.Printf("export backup: %v", err)
		}
	})

	var restoring sync.Mutex
	mux.HandleFunc("POST /api/backup/restore", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		if !restoring.TryLock() {
			writeError(w, http.StatusConflict, "restore_busy", "A restore is already in progress")
			return
		}
		defer restoring.Unlock()
		form, err := upload.Receive(w, r, cfg.DataRoot, maxBackupBytes)
		if errors.Is(err, upload.ErrMissingFile) {
			writeError(w, http.StatusBadRequest, "missing_backup", "Choose an Ardor backup ZIP file")
			return
		}
		if err != nil {
			writeUploadError(w, "backup_upload_failed", err)
			return
		}
		defer closeUpload(form)
		result, err := backupstore.Import(cfg.DataRoot, form.File, form.Size)
		if err != nil {
			writeError(w, http.StatusBadRequest, "invalid_backup", err.Error())
			return
		}
		if err := runtimeStore.QueueAssetReload(); err != nil {
			log.Printf("queue asset reload after restore: %v", err)
		}
		writeJSON(w, http.StatusOK, result)
	})

	mux.HandleFunc("GET /api/presets/banks/{bank}/slots/{slot}", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		bank, slot, ok := parseSlot(w, r)
		if !ok {
			return
		}
		presetSlot, err := presetStore.Load(bank, slot)
		if err != nil {
			writeError(w, http.StatusNotFound, "preset_not_found", err.Error())
			return
		}
		writeJSON(w, http.StatusOK, presetSlot)
	})

	mux.HandleFunc("PUT /api/presets/banks/{bank}/slots/{slot}", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		bank, slot, ok := parseSlot(w, r)
		if !ok {
			return
		}
		var preset presets.Preset
		decoder := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<20))
		if err := decoder.Decode(&preset); err != nil {
			writeError(w, http.StatusBadRequest, "invalid_json", err.Error())
			return
		}
		presetSlot, err := presetStore.SaveIfMatch(bank, slot, preset, strings.Trim(r.Header.Get("If-Match"), `"`))
		if errors.Is(err, presets.ErrRevisionConflict) {
			writeError(w, http.StatusPreconditionFailed, "preset_revision_conflict", err.Error())
			return
		}
		if err != nil {
			writeError(w, http.StatusBadRequest, "preset_save_failed", err.Error())
			return
		}
		writeJSON(w, http.StatusOK, presetSlot)
	})

	mux.HandleFunc("POST /api/presets/banks/{bank}/slots/{slot}/apply", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		bank, slot, ok := parseSlot(w, r)
		if !ok {
			return
		}
		preset, err := presetStore.Load(bank, slot)
		if err != nil {
			writeError(w, http.StatusNotFound, "preset_not_found", err.Error())
			return
		}
		if err := presets.ValidateRunnableAt(preset.Preset, cfg.DataRoot); err != nil {
			writeError(w, http.StatusBadRequest, "preset_not_runnable", err.Error())
			return
		}
		var request struct {
			SceneID  string `json:"sceneId"`
			Revision string `json:"revision"`
		}
		if r.ContentLength != 0 && !decodeLocalJSON(w, r, &request, 4096) {
			return
		}
		if request.Revision != "" && request.Revision != preset.Revision {
			writeError(w, http.StatusPreconditionFailed, "preset_revision_conflict", presets.ErrRevisionConflict.Error())
			return
		}
		if len(request.SceneID) > 128 {
			writeError(w, http.StatusBadRequest, "invalid_scene", "Scene identifier is too long")
			return
		}
		if request.SceneID != "" && !presetContainsScene(preset.Preset, request.SceneID) {
			writeError(w, http.StatusBadRequest, "scene_not_found", "Scene does not exist in this preset revision")
			return
		}
		id, err := runtimeStore.QueueApplyPresetSceneWithID(bank, slot, request.SceneID, preset.Revision)
		if err != nil {
			writeError(w, http.StatusServiceUnavailable, "runtime_command_failed", err.Error())
			return
		}
		writeJSON(w, http.StatusAccepted, map[string]any{
			"accepted": true, "id": id, "state": "pending", "bank": bank, "slot": slot,
			"message": "apply request queued",
		})
	})

	mux.HandleFunc("GET /api/runtime/apply/{id}", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		status, err := runtimeStore.ReadApplyStatus(r.PathValue("id"))
		if errors.Is(err, os.ErrNotExist) {
			writeError(w, http.StatusNotFound, "apply_not_found", "Apply request was not found")
			return
		}
		if err != nil {
			writeError(w, http.StatusInternalServerError, "apply_status_failed", err.Error())
			return
		}
		code := http.StatusOK
		if status.State == "pending" {
			code = http.StatusAccepted
		}
		writeJSON(w, code, status)
	})

	mux.HandleFunc("POST /api/runtime/scenes/{sceneId}/recall", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		active, err := runtimeStore.ReadActivePreset()
		if err != nil || active.Generation == 0 {
			writeError(w, http.StatusConflict, "scene_runtime_unavailable", "No scene-capable preset revision is active")
			return
		}
		var request struct {
			Generation uint64 `json:"generation"`
			RequestID  string `json:"requestId"`
		}
		if !decodeLocalJSON(w, r, &request, 4096) {
			return
		}
		if request.Generation != active.Generation {
			writeError(w, http.StatusConflict, "stale_scene_generation", "The pedal is running a different preset revision")
			return
		}
		sceneID := r.PathValue("sceneId")
		if sceneID == "" || len(sceneID) > 128 || request.RequestID == "" || len(request.RequestID) > 128 {
			writeError(w, http.StatusBadRequest, "invalid_scene_recall", "Scene and request identifiers are required")
			return
		}
		for _, previous := range active.SceneRecalls {
			if previous.RequestID == request.RequestID {
				if previous.SceneID != sceneID {
					writeError(w, http.StatusConflict, "scene_request_id_reused", "Request ID belongs to a different scene")
					return
				}
				writeJSON(w, http.StatusOK, map[string]any{
					"accepted":   previous.State == "queued" || previous.State == "applied",
					"generation": active.Generation, "sceneId": sceneID, "requestId": request.RequestID,
					"state": previous.State, "message": previous.Message,
				})
				return
			}
		}
		if active.SceneRecallBlocked != "" {
			writeError(w, http.StatusConflict, "scene_recall_blocked", active.SceneRecallBlocked)
			return
		}
		if !slices.Contains(active.SceneIDs, sceneID) {
			writeError(w, http.StatusNotFound, "scene_not_found", "Scene does not exist in the active preset")
			return
		}
		if err := runtimeStore.QueueSceneRecall(request.Generation, sceneID, request.RequestID); err != nil {
			writeError(w, http.StatusServiceUnavailable, "runtime_command_failed", err.Error())
			return
		}
		writeJSON(w, http.StatusAccepted, map[string]any{
			"accepted": true, "generation": request.Generation, "sceneId": sceneID,
			"requestId": request.RequestID, "state": "queued",
		})
	})

	mux.HandleFunc("GET /api/runtime/scenes/recalls/{requestId}", func(w http.ResponseWriter, r *http.Request) {
		if !authorized(w, r, cfg, authStore) {
			return
		}
		generation, parseErr := strconv.ParseUint(r.URL.Query().Get("generation"), 10, 64)
		active, err := runtimeStore.ReadActivePreset()
		if parseErr != nil || err != nil || generation == 0 || generation != active.Generation {
			writeError(w, http.StatusConflict, "stale_scene_generation", "The pedal is running a different preset revision")
			return
		}
		requestID := r.PathValue("requestId")
		for _, result := range active.SceneRecalls {
			if result.RequestID == requestID {
				writeJSON(w, http.StatusOK, result)
				return
			}
		}
		writeJSON(w, http.StatusAccepted, runtimecontrol.SceneRecallStatus{RequestID: requestID, State: "queued"})
	})

	mux.HandleFunc("GET /api/runtime/preview", previewWebSocket(cfg, authStore))

	mux.Handle("GET /", webUIHandler(webFiles))

	return withCORS(mux), nil
}

func versionOrDefault(value string) string {
	return stringOrDefault(value, "0.0.0")
}

func presetContainsScene(preset presets.Preset, sceneID string) bool {
	sceneSet, ok := preset["sceneSet"].(map[string]any)
	if !ok {
		return false
	}
	scenes, ok := sceneSet["scenes"].([]any)
	if !ok {
		return false
	}
	for _, value := range scenes {
		scene, ok := value.(map[string]any)
		if ok && scene["id"] == sceneID {
			return true
		}
	}
	return false
}

func stringOrDefault(value, fallback string) string {
	if strings.TrimSpace(value) == "" {
		return fallback
	}
	return value
}

func webUIHandler(webFiles fs.FS) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/api" || strings.HasPrefix(r.URL.Path, "/api/") {
			http.NotFound(w, r)
			return
		}

		setWebSecurityHeaders(w)
		assetPath := strings.TrimPrefix(path.Clean(r.URL.Path), "/")
		if assetPath == "." || assetPath == "" {
			serveWebFile(w, r, webFiles, "index.html", false)
			return
		}
		if _, err := fs.Stat(webFiles, assetPath); err == nil {
			serveWebFile(w, r, webFiles, assetPath, strings.HasPrefix(assetPath, "assets/"))
			return
		}
		if path.Ext(assetPath) != "" {
			http.NotFound(w, r)
			return
		}
		serveWebFile(w, r, webFiles, "index.html", false)
	})
}

func serveWebFile(w http.ResponseWriter, r *http.Request, webFiles fs.FS, name string, immutable bool) {
	contents, err := fs.ReadFile(webFiles, name)
	if err != nil {
		http.NotFound(w, r)
		return
	}
	contentType := mime.TypeByExtension(path.Ext(name))
	if contentType != "" {
		w.Header().Set("Content-Type", contentType)
	}
	if immutable {
		w.Header().Set("Cache-Control", "public, max-age=31536000, immutable")
	} else {
		w.Header().Set("Cache-Control", "no-cache")
	}
	http.ServeContent(w, r, name, time.Time{}, bytes.NewReader(contents))
}

func setWebSecurityHeaders(w http.ResponseWriter) {
	w.Header().Set("Content-Security-Policy", "default-src 'self'; connect-src 'self'; img-src 'self' data: https://assets.tone3000.com; style-src 'self' 'unsafe-inline'; script-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'self'")
	w.Header().Set("Referrer-Policy", "no-referrer")
	w.Header().Set("X-Content-Type-Options", "nosniff")
	w.Header().Set("X-Frame-Options", "DENY")
}

// Development origins for the Vite dev server; the device serves the manager
// from its own origin in production.
var allowedOrigins = map[string]struct{}{
	"http://localhost:1420": {},
	"http://127.0.0.1:1420": {},
}

func withCORS(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		origin := r.Header.Get("Origin")
		_, allowed := allowedOrigins[origin]
		if allowed {
			w.Header().Set("Access-Control-Allow-Origin", origin)
			w.Header().Set("Access-Control-Allow-Credentials", "true")
			w.Header().Set("Access-Control-Allow-Methods", "GET, POST, PUT, PATCH, DELETE, OPTIONS")
			w.Header().Set("Access-Control-Allow-Headers", "Authorization, Content-Type, If-Match")
			w.Header().Set("Access-Control-Max-Age", "600")
			w.Header().Add("Vary", "Origin")
		}
		if r.Method == http.MethodOptions && allowed {
			w.WriteHeader(http.StatusNoContent)
			return
		}
		next.ServeHTTP(w, r)
	})
}

func authorized(w http.ResponseWriter, r *http.Request, cfg config.Config, authStore *localauth.Store) bool {
	if !cfg.AuthEnabled {
		return true
	}
	if r.Method != http.MethodGet && r.Method != http.MethodHead && !requireLocalOrigin(w, r) {
		return false
	}
	if _, ok := authenticateRequest(r, authStore); ok {
		return true
	}
	w.Header().Set("WWW-Authenticate", `Bearer realm="ardor-local-session"`)
	writeError(w, http.StatusUnauthorized, "unauthorized", "Local sign-in is required")
	return false
}

// The on-pedal UI talks to managerd over the loopback interface. This narrowly
// scoped exception avoids storing a browser session token in the audio process;
// LAN clients continue through the normal authentication and origin checks.
func authorizedUpdateClient(w http.ResponseWriter, r *http.Request, cfg config.Config, authStore *localauth.Store) bool {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err == nil && net.ParseIP(host).IsLoopback() && r.Header.Get("X-Ardor-Device-UI") == "1" {
		return true
	}
	return authorized(w, r, cfg, authStore)
}

func requireDeviceUI(w http.ResponseWriter, r *http.Request) bool {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err == nil && net.ParseIP(host).IsLoopback() && r.Host == "127.0.0.1" &&
		r.Header.Get("X-Ardor-Device-UI") == "1" && r.Header.Get("Origin") == "" {
		return true
	}
	writeError(w, http.StatusForbidden, "device_ui_required", "Use the settings on the pedal")
	return false
}

func authenticateRequest(r *http.Request, authStore *localauth.Store) (localauth.Account, bool) {
	token, ok := localSessionToken(r)
	if !ok || authStore == nil {
		return localauth.Account{}, false
	}
	return authStore.Authenticate(token, time.Now().UTC())
}

func localSessionToken(r *http.Request) (string, bool) {
	if authorization := r.Header.Get("Authorization"); strings.HasPrefix(authorization, "Bearer ") && !strings.ContainsAny(authorization[7:], " \t\r\n") && authorization[7:] != "" {
		return authorization[7:], true
	}
	cookie, err := r.Cookie("ardor_local_session")
	return cookieValue(cookie, err)
}

func cookieValue(cookie *http.Cookie, err error) (string, bool) {
	if cookie == nil || err != nil || cookie.Value == "" {
		return "", false
	}
	return cookie.Value, true
}

func setLocalSessionCookie(w http.ResponseWriter, token string) {
	http.SetCookie(w, &http.Cookie{
		Name: "ardor_local_session", Value: token, Path: "/", MaxAge: 24 * 60 * 60,
		HttpOnly: true, SameSite: http.SameSiteStrictMode,
	})
}

func clearLocalSessionCookie(w http.ResponseWriter) {
	http.SetCookie(w, &http.Cookie{
		Name: "ardor_local_session", Value: "", Path: "/", MaxAge: -1,
		HttpOnly: true, SameSite: http.SameSiteStrictMode,
	})
}

func writeLocalAuthResult(w http.ResponseWriter, r *http.Request, status int, account localauth.Account, token string) {
	result := map[string]any{"account": account}
	if _, allowedOrigin := allowedOrigins[r.Header.Get("Origin")]; allowedOrigin {
		result["sessionToken"] = token
	}
	writeJSON(w, status, result)
}

func requireLocalOrigin(w http.ResponseWriter, r *http.Request) bool {
	origin := r.Header.Get("Origin")
	if _, allowed := allowedOrigins[origin]; allowed {
		return true
	}
	parsed, err := url.Parse(origin)
	if err != nil || parsed.Scheme != "http" || parsed.Host != r.Host || parsed.User != nil {
		writeError(w, http.StatusForbidden, "invalid_origin", "Request origin is not allowed")
		return false
	}
	hostname := parsed.Hostname()
	if hostname != "localhost" && !strings.HasSuffix(hostname, ".local") && net.ParseIP(hostname) == nil {
		writeError(w, http.StatusForbidden, "invalid_host", "Request host is not a local device address")
		return false
	}
	return true
}

func decodeLocalJSON(w http.ResponseWriter, r *http.Request, value any, limit int64) bool {
	if mediaType, _, err := mime.ParseMediaType(r.Header.Get("Content-Type")); err != nil || mediaType != "application/json" {
		writeError(w, http.StatusUnsupportedMediaType, "json_required", "Content-Type must be application/json")
		return false
	}
	decoder := json.NewDecoder(http.MaxBytesReader(w, r.Body, limit))
	decoder.DisallowUnknownFields()
	if err := decoder.Decode(value); err != nil {
		writeError(w, http.StatusBadRequest, "invalid_json", "Request body is invalid")
		return false
	}
	var extra any
	if err := decoder.Decode(&extra); !errors.Is(err, io.EOF) {
		writeError(w, http.StatusBadRequest, "invalid_json", "Request body must contain exactly one JSON value")
		return false
	}
	return true
}

type authFailureWindow struct {
	count     int
	expiresAt time.Time
}

type authFailureLimiter struct {
	mu       sync.Mutex
	maximum  int
	duration time.Duration
	windows  map[string]authFailureWindow
}

func newAuthFailureLimiter(maximum int, duration time.Duration) *authFailureLimiter {
	return &authFailureLimiter{maximum: maximum, duration: duration, windows: make(map[string]authFailureWindow)}
}

func (limiter *authFailureLimiter) blocked(client string, now time.Time) bool {
	limiter.mu.Lock()
	defer limiter.mu.Unlock()
	window, ok := limiter.windows[client]
	if !ok || !window.expiresAt.After(now) {
		delete(limiter.windows, client)
		return false
	}
	return window.count >= limiter.maximum
}

func (limiter *authFailureLimiter) recordFailure(client string, now time.Time) {
	limiter.mu.Lock()
	defer limiter.mu.Unlock()
	window := limiter.windows[client]
	if !window.expiresAt.After(now) {
		window = authFailureWindow{expiresAt: now.Add(limiter.duration)}
	}
	window.count++
	limiter.windows[client] = window
}

func (limiter *authFailureLimiter) clear(client string) {
	limiter.mu.Lock()
	defer limiter.mu.Unlock()
	delete(limiter.windows, client)
}

func requestClient(r *http.Request) string {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err == nil && host != "" {
		return host
	}
	return r.RemoteAddr
}

func assetKindFromPath(value string) (assets.Kind, bool) {
	switch value {
	case "models":
		return assets.KindModel, true
	case "irs":
		return assets.KindIR, true
	case "reverb-irs":
		return assets.KindReverbIR, true
	default:
		return "", false
	}
}

func assetRelativePath(kind assets.Kind, id string) string {
	switch kind {
	case assets.KindModel:
		return "models/" + id
	case assets.KindReverbIR:
		return "reverb-irs/" + id
	default:
		return "irs/" + id
	}
}

func parseSlot(w http.ResponseWriter, r *http.Request) (int, int, bool) {
	bank, err := strconv.Atoi(r.PathValue("bank"))
	if err != nil {
		writeError(w, http.StatusBadRequest, "invalid_bank", err.Error())
		return 0, 0, false
	}
	slot, err := strconv.Atoi(r.PathValue("slot"))
	if err != nil {
		writeError(w, http.StatusBadRequest, "invalid_slot", err.Error())
		return 0, 0, false
	}
	if bank < 0 || bank > 99 || slot < 0 || slot > 3 {
		writeError(w, http.StatusBadRequest, "slot_out_of_range", "preset slot out of range")
		return 0, 0, false
	}
	return bank, slot, true
}

func writeJSON(w http.ResponseWriter, status int, body any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(body)
}

func writeError(w http.ResponseWriter, status int, code string, message string) {
	writeJSON(w, status, errorResponse{Error: code, Message: message})
}

func ListenAddress(cfg config.Config) string {
	return fmt.Sprintf("%s:%d", strings.TrimSpace(cfg.Bind), cfg.Port)
}
