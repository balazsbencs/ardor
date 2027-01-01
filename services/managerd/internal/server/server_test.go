package server

import (
	"bytes"
	"crypto/ed25519"
	"crypto/rand"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"mime/multipart"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"testing/fstest"
	"time"

	"ardor.local/managerd/internal/config"
	"ardor.local/managerd/internal/presets"
)

func TestDeviceHostedManagerUI(t *testing.T) {
	webFiles := fstest.MapFS{
		"index.html":     {Data: []byte(`<!doctype html><title>Ardor Manager</title><div id="root"></div>`)},
		"assets/app.js":  {Data: []byte(`console.log("ardor")`)},
		"assets/app.css": {Data: []byte(`body { color: green; }`)},
	}
	handler := NewWithWebUI(config.Config{DataRoot: t.TempDir(), AuthEnabled: false}, webFiles)

	for _, requestPath := range []string{"/", "/presets/banks/2"} {
		response := httptest.NewRecorder()
		handler.ServeHTTP(response, httptest.NewRequest(http.MethodGet, requestPath, nil))
		if response.Code != http.StatusOK || !bytes.Contains(response.Body.Bytes(), []byte("Ardor Manager")) {
			t.Fatalf("ui path=%s status=%d body=%s", requestPath, response.Code, response.Body.String())
		}
		if cache := response.Header().Get("Cache-Control"); cache != "no-cache" {
			t.Fatalf("ui cache=%q", cache)
		}
		csp := response.Header().Get("Content-Security-Policy")
		if !strings.Contains(csp, "img-src 'self' data: https://assets.tone3000.com;") {
			t.Fatalf("device-hosted UI does not allow TONE3000 images: %q", csp)
		}
	}

	asset := httptest.NewRecorder()
	handler.ServeHTTP(asset, httptest.NewRequest(http.MethodGet, "/assets/app.js", nil))
	if asset.Code != http.StatusOK || !bytes.Contains(asset.Body.Bytes(), []byte("ardor")) {
		t.Fatalf("asset status=%d body=%s", asset.Code, asset.Body.String())
	}
	if cache := asset.Header().Get("Cache-Control"); cache != "public, max-age=31536000, immutable" {
		t.Fatalf("asset cache=%q", cache)
	}

	missingAPI := httptest.NewRecorder()
	handler.ServeHTTP(missingAPI, httptest.NewRequest(http.MethodGet, "/api/missing", nil))
	if missingAPI.Code != http.StatusNotFound || bytes.Contains(missingAPI.Body.Bytes(), []byte("Ardor Manager")) {
		t.Fatalf("missing API status=%d body=%s", missingAPI.Code, missingAPI.Body.String())
	}

	missingAsset := httptest.NewRecorder()
	handler.ServeHTTP(missingAsset, httptest.NewRequest(http.MethodGet, "/assets/missing.js", nil))
	if missingAsset.Code != http.StatusNotFound {
		t.Fatalf("missing asset status=%d body=%s", missingAsset.Code, missingAsset.Body.String())
	}
}

func TestDeviceAndAuth(t *testing.T) {
	handler := New(config.Config{DataRoot: t.TempDir(), AuthEnabled: true})

	device := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodGet, "/api/device", nil)
	handler.ServeHTTP(device, req)
	if device.Code != http.StatusOK {
		t.Fatalf("device status=%d", device.Code)
	}
	if !bytes.Contains(device.Body.Bytes(), []byte(`"authEnabled":true`)) {
		t.Fatalf("device body=%s", device.Body.String())
	}
	if !bytes.Contains(device.Body.Bytes(), []byte(`"supportedPresetVersion":4`)) {
		t.Fatalf("device does not advertise scene-capable presets: %s", device.Body.String())
	}

	unauthorized := httptest.NewRecorder()
	req = httptest.NewRequest(http.MethodGet, "/api/assets/models", nil)
	handler.ServeHTTP(unauthorized, req)
	if unauthorized.Code != http.StatusUnauthorized {
		t.Fatalf("unauthorized status=%d", unauthorized.Code)
	}
}

func TestDeviceReportsSignedUpdateCapability(t *testing.T) {
	root := t.TempDir()
	publicKey, _, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	keyPath := filepath.Join(root, "update.pub")
	if err := os.WriteFile(keyPath, []byte(base64.StdEncoding.EncodeToString(publicKey)+"\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	handler := New(config.Config{
		DataRoot: root, AuthEnabled: false, UpdatePublicKey: keyPath,
		SoftwareVersion: "0.1.24", BaseSystemVersion: "0.1.24", UpdaterVersion: "1.0.0",
	})
	response := httptest.NewRecorder()
	handler.ServeHTTP(response, httptest.NewRequest(http.MethodGet, "/api/device", nil))
	if response.Code != http.StatusOK || !bytes.Contains(response.Body.Bytes(), []byte(`"softwareUpdate":true`)) || !bytes.Contains(response.Body.Bytes(), []byte(`"softwareVersion":"0.1.24"`)) {
		t.Fatalf("device status=%d body=%s", response.Code, response.Body.String())
	}
	status := httptest.NewRecorder()
	handler.ServeHTTP(status, httptest.NewRequest(http.MethodGet, "/api/system/update/status", nil))
	if status.Code != http.StatusOK || !bytes.Contains(status.Body.Bytes(), []byte(`"installedVersion":"0.1.24"`)) {
		t.Fatalf("update status=%d body=%s", status.Code, status.Body.String())
	}
}

func TestAuthCanBeDisabledForTesting(t *testing.T) {
	handler := New(config.Config{DataRoot: t.TempDir(), AuthEnabled: false})
	response := httptest.NewRecorder()
	handler.ServeHTTP(response, httptest.NewRequest(http.MethodGet, "/api/assets/models", nil))
	if response.Code != http.StatusOK {
		t.Fatalf("auth-off status=%d body=%s", response.Code, response.Body.String())
	}
}

func TestDeviceUIUpdateAuthorizationIsLoopbackOnly(t *testing.T) {
	for _, test := range []struct {
		name       string
		remoteAddr string
		want       bool
	}{
		{name: "pedal process", remoteAddr: "127.0.0.1:42000", want: true},
		{name: "LAN client", remoteAddr: "192.0.2.25:42000", want: false},
	} {
		t.Run(test.name, func(t *testing.T) {
			request := httptest.NewRequest(http.MethodGet, "/api/system/update/status", nil)
			request.RemoteAddr = test.remoteAddr
			request.Header.Set("X-Ardor-Device-UI", "1")
			response := httptest.NewRecorder()
			if got := authorizedUpdateClient(response, request, config.Config{AuthEnabled: true}, nil); got != test.want {
				t.Fatalf("authorizedUpdateClient()=%v want %v", got, test.want)
			}
		})
	}
}

func TestAuthFailureLimiterExpiresAndClears(t *testing.T) {
	limiter := newAuthFailureLimiter(2, time.Minute)
	now := time.Unix(100, 0)
	limiter.recordFailure("192.0.2.1", now)
	if limiter.blocked("192.0.2.1", now) {
		t.Fatal("client was blocked before reaching the failure limit")
	}
	limiter.recordFailure("192.0.2.1", now)
	if !limiter.blocked("192.0.2.1", now) {
		t.Fatal("client was not blocked after reaching the failure limit")
	}
	if limiter.blocked("192.0.2.1", now.Add(time.Minute)) {
		t.Fatal("expired failure window remained blocked")
	}
	limiter.recordFailure("192.0.2.1", now)
	limiter.clear("192.0.2.1")
	if limiter.blocked("192.0.2.1", now) {
		t.Fatal("successful authentication did not clear failure window")
	}
}

func TestLocalJSONRejectsTrailingValues(t *testing.T) {
	request := httptest.NewRequest(http.MethodPost, "/", bytes.NewBufferString(`{"username":"owner"} {"username":"other"}`))
	request.Header.Set("Content-Type", "application/json")
	response := httptest.NewRecorder()
	var body struct {
		Username string `json:"username"`
	}
	if decodeLocalJSON(response, request, &body, 1024) {
		t.Fatal("multiple JSON values were accepted")
	}
	if response.Code != http.StatusBadRequest {
		t.Fatalf("trailing JSON status=%d body=%s", response.Code, response.Body.String())
	}
}

func TestLocalSetupLoginAndSessionOriginChecks(t *testing.T) {
	dataRoot := t.TempDir()
	handler := New(config.Config{DataRoot: dataRoot, AuthEnabled: true})

	status := httptest.NewRecorder()
	handler.ServeHTTP(status, httptest.NewRequest(http.MethodGet, "/api/auth/status", nil))
	if status.Code != http.StatusOK || !bytes.Contains(status.Body.Bytes(), []byte(`"state":"setup_required"`)) {
		t.Fatalf("initial auth status=%d body=%s", status.Code, status.Body.String())
	}
	var setup struct {
		ManualCode string `json:"manualCode"`
	}
	setupBytes, err := os.ReadFile(filepath.Join(dataRoot, "runtime", "local-access", "setup.json"))
	if err != nil || json.Unmarshal(setupBytes, &setup) != nil || setup.ManualCode == "" {
		t.Fatalf("physical setup code=%q err=%v", setupBytes, err)
	}

	setupBody := bytes.NewBufferString(fmt.Sprintf(`{"setupCode":%q,"username":"owner","password":"a separate local password"}`, setup.ManualCode))
	setupRequest := httptest.NewRequest(http.MethodPost, "/api/auth/setup", setupBody)
	setupRequest.Host = "pedal.local"
	setupRequest.Header.Set("Content-Type", "application/json")
	setupRequest.Header.Set("Origin", "http://pedal.local")
	setupResponse := httptest.NewRecorder()
	handler.ServeHTTP(setupResponse, setupRequest)
	if setupResponse.Code != http.StatusCreated || len(setupResponse.Result().Cookies()) != 1 {
		t.Fatalf("setup status=%d body=%s", setupResponse.Code, setupResponse.Body.String())
	}
	cookie := setupResponse.Result().Cookies()[0]
	if !cookie.HttpOnly || cookie.SameSite != http.SameSiteStrictMode || cookie.Secure {
		t.Fatalf("local session cookie flags=%+v", cookie)
	}
	if bytes.Contains(setupResponse.Body.Bytes(), []byte("sessionToken")) {
		t.Fatal("browser setup response exposed the local session token")
	}

	loginRequest := httptest.NewRequest(http.MethodPost, "/api/auth/login", bytes.NewBufferString(`{"username":"owner","password":"a separate local password"}`))
	loginRequest.Header.Set("Content-Type", "application/json")
	loginRequest.Header.Set("Origin", "http://localhost:1420")
	loginResponse := httptest.NewRecorder()
	handler.ServeHTTP(loginResponse, loginRequest)
	if loginResponse.Code != http.StatusOK || !bytes.Contains(loginResponse.Body.Bytes(), []byte(`"sessionToken"`)) {
		t.Fatalf("development-origin login status=%d body=%s", loginResponse.Code, loginResponse.Body.String())
	}

	assetsRequest := httptest.NewRequest(http.MethodGet, "/api/assets/models", nil)
	assetsRequest.AddCookie(cookie)
	assetsResponse := httptest.NewRecorder()
	handler.ServeHTTP(assetsResponse, assetsRequest)
	if assetsResponse.Code != http.StatusOK {
		t.Fatalf("session read status=%d body=%s", assetsResponse.Code, assetsResponse.Body.String())
	}

	mutationRequest := httptest.NewRequest(http.MethodPost, "/api/presets/banks/0/slots/0/apply", nil)
	mutationRequest.AddCookie(cookie)
	mutationResponse := httptest.NewRecorder()
	handler.ServeHTTP(mutationResponse, mutationRequest)
	if mutationResponse.Code != http.StatusForbidden {
		t.Fatalf("originless mutation status=%d body=%s", mutationResponse.Code, mutationResponse.Body.String())
	}

	resetRequest := httptest.NewRequest(http.MethodPost, "/api/auth/reset-local-access", nil)
	resetRequest.Host = "pedal.local"
	resetRequest.Header.Set("Origin", "http://pedal.local")
	resetRequest.AddCookie(cookie)
	resetResponse := httptest.NewRecorder()
	handler.ServeHTTP(resetResponse, resetRequest)
	if resetResponse.Code != http.StatusNoContent {
		t.Fatalf("local reset status=%d body=%s", resetResponse.Code, resetResponse.Body.String())
	}
	afterReset := httptest.NewRecorder()
	handler.ServeHTTP(afterReset, httptest.NewRequest(http.MethodGet, "/api/auth/status", nil))
	if !bytes.Contains(afterReset.Body.Bytes(), []byte(`"state":"setup_required"`)) {
		t.Fatalf("auth state after reset=%s", afterReset.Body.String())
	}
}

func TestWiFiSettingsCanBeProvisionedAtRuntime(t *testing.T) {
	dataRoot := t.TempDir()
	handler := New(config.Config{DataRoot: dataRoot, AuthEnabled: false})

	update := httptest.NewRecorder()
	handler.ServeHTTP(update, httptest.NewRequest(
		http.MethodPut,
		"/api/settings/wifi",
		bytes.NewBufferString(`{"ssid":"Stage Network","password":"pedal-secret","country":"HU"}`),
	))
	if update.Code != http.StatusAccepted {
		t.Fatalf("update status=%d body=%s", update.Code, update.Body.String())
	}

	body, err := os.ReadFile(filepath.Join(dataRoot, "wifi", "wpa_supplicant.conf"))
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Contains(body, []byte(`ssid="Stage Network"`)) || !bytes.Contains(body, []byte(`psk="pedal-secret"`)) {
		t.Fatalf("config=%s", body)
	}

	get := httptest.NewRecorder()
	handler.ServeHTTP(get, httptest.NewRequest(http.MethodGet, "/api/settings/wifi", nil))
	if get.Code != http.StatusOK || !bytes.Contains(get.Body.Bytes(), []byte(`"ssid":"Stage Network"`)) {
		t.Fatalf("get status=%d body=%s", get.Code, get.Body.String())
	}
	if bytes.Contains(get.Body.Bytes(), []byte("pedal-secret")) {
		t.Fatalf("GET exposed password: %s", get.Body.String())
	}
}

func TestDevelopmentOriginCORS(t *testing.T) {
	handler := New(config.Config{DataRoot: t.TempDir(), AuthEnabled: false})

	request := httptest.NewRequest(http.MethodGet, "/api/device", nil)
	request.Header.Set("Origin", "http://localhost:1420")
	response := httptest.NewRecorder()
	handler.ServeHTTP(response, request)
	if response.Code != http.StatusOK {
		t.Fatalf("device status=%d", response.Code)
	}
	if origin := response.Header().Get("Access-Control-Allow-Origin"); origin != "http://localhost:1420" {
		t.Fatalf("allow origin=%q", origin)
	}

	preflight := httptest.NewRequest(http.MethodOptions, "/api/assets/models", nil)
	preflight.Header.Set("Origin", "http://localhost:1420")
	preflight.Header.Set("Access-Control-Request-Method", http.MethodPost)
	preflight.Header.Set("Access-Control-Request-Headers", "authorization,content-type")
	preflightResponse := httptest.NewRecorder()
	handler.ServeHTTP(preflightResponse, preflight)
	if preflightResponse.Code != http.StatusNoContent {
		t.Fatalf("preflight status=%d", preflightResponse.Code)
	}
	if headers := preflightResponse.Header().Get("Access-Control-Allow-Headers"); headers != "Authorization, Content-Type, If-Match" {
		t.Fatalf("allow headers=%q", headers)
	}
}

func TestAssetUploadPresetSaveAndApply(t *testing.T) {
	dataRoot := t.TempDir()
	handler := New(config.Config{DataRoot: dataRoot, AuthEnabled: false})

	body := &bytes.Buffer{}
	writer := multipart.NewWriter(body)
	part, err := writer.CreateFormFile("file", "Clean Amp.nam")
	if err != nil {
		t.Fatal(err)
	}
	if _, err := part.Write([]byte("nam-bytes")); err != nil {
		t.Fatal(err)
	}
	if err := writer.Close(); err != nil {
		t.Fatal(err)
	}

	upload := httptest.NewRecorder()
	req := httptest.NewRequest(http.MethodPost, "/api/assets/models", body)
	req.Header.Set("Content-Type", writer.FormDataContentType())
	req.Header.Set("Authorization", "Bearer secret")
	handler.ServeHTTP(upload, req)
	if upload.Code != http.StatusCreated {
		t.Fatalf("upload status=%d body=%s", upload.Code, upload.Body.String())
	}
	if !bytes.Contains(upload.Body.Bytes(), []byte(`models/Clean_Amp.nam`)) {
		t.Fatalf("upload body=%s", upload.Body.String())
	}
	assertQueuedCommand(t, dataRoot, "reload_assets")

	preset := presets.Preset{
		"version": float64(1),
		"name":    "HTTP Preset",
		"routing": "serial",
		"global": map[string]any{
			"inputGainDb":   float64(0),
			"outputGainDb":  float64(0),
			"safetyLimitDb": float64(-1),
		},
		"blocks": []any{
			map[string]any{"id": "block-1", "type": "nam", "enabled": true, "asset": "models/Clean_Amp.nam", "params": map[string]any{}},
		},
	}
	presetBytes, _ := json.Marshal(preset)
	save := httptest.NewRecorder()
	req = httptest.NewRequest(http.MethodPut, "/api/presets/banks/0/slots/0", bytes.NewReader(presetBytes))
	req.Header.Set("Authorization", "Bearer secret")
	handler.ServeHTTP(save, req)
	if save.Code != http.StatusOK {
		t.Fatalf("save status=%d body=%s", save.Code, save.Body.String())
	}

	get := httptest.NewRecorder()
	req = httptest.NewRequest(http.MethodGet, "/api/presets/banks/0/slots/0", nil)
	req.Header.Set("Authorization", "Bearer secret")
	handler.ServeHTTP(get, req)
	if get.Code != http.StatusOK || !bytes.Contains(get.Body.Bytes(), []byte("HTTP Preset")) {
		t.Fatalf("get status=%d body=%s", get.Code, get.Body.String())
	}

	apply := httptest.NewRecorder()
	req = httptest.NewRequest(http.MethodPost, "/api/presets/banks/0/slots/0/apply", nil)
	req.Header.Set("Authorization", "Bearer secret")
	handler.ServeHTTP(apply, req)
	if apply.Code != http.StatusAccepted {
		t.Fatalf("apply status=%d body=%s", apply.Code, apply.Body.String())
	}
	var applyResponse struct {
		ID    string `json:"id"`
		State string `json:"state"`
	}
	if err := json.Unmarshal(apply.Body.Bytes(), &applyResponse); err != nil {
		t.Fatal(err)
	}
	if applyResponse.ID == "" || applyResponse.State != "pending" {
		t.Fatalf("apply response=%s", apply.Body.String())
	}
	status := httptest.NewRecorder()
	handler.ServeHTTP(status, httptest.NewRequest(http.MethodGet,
		"/api/runtime/apply/"+applyResponse.ID, nil))
	if status.Code != http.StatusAccepted || !bytes.Contains(status.Body.Bytes(), []byte(`"state":"pending"`)) {
		t.Fatalf("apply status=%d body=%s", status.Code, status.Body.String())
	}
	assertQueuedCommand(t, dataRoot, "apply_preset")
}

func TestApplyRejectsIncompleteWdwDraft(t *testing.T) {
	dataRoot := t.TempDir()
	handler := New(config.Config{DataRoot: dataRoot, AuthEnabled: false})
	preset := map[string]any{
		"version": float64(3), "name": "Incomplete WDW", "routing": "wdw",
		"global": map[string]any{"inputGainDb": float64(0), "outputGainDb": float64(0), "safetyLimitDb": float64(-1)},
		"blocks": []any{},
		"wdw": map[string]any{
			"dry": map[string]any{"blocks": []any{}, "enabled": true, "levelDb": float64(0), "pan": float64(0)},
			"wet": map[string]any{"blocks": []any{}, "enabled": true, "levelDb": float64(0), "width": float64(1)},
		},
	}
	body, _ := json.Marshal(preset)
	save := httptest.NewRecorder()
	handler.ServeHTTP(save, httptest.NewRequest(http.MethodPut,
		"/api/presets/banks/0/slots/0", bytes.NewReader(body)))
	if save.Code != http.StatusOK {
		t.Fatalf("save status=%d body=%s", save.Code, save.Body.String())
	}
	apply := httptest.NewRecorder()
	handler.ServeHTTP(apply, httptest.NewRequest(http.MethodPost,
		"/api/presets/banks/0/slots/0/apply", nil))
	if apply.Code != http.StatusBadRequest || !bytes.Contains(apply.Body.Bytes(), []byte(`"preset_not_runnable"`)) {
		t.Fatalf("apply status=%d body=%s", apply.Code, apply.Body.String())
	}
}

func TestSceneRecallRequiresActiveGeneration(t *testing.T) {
	dataRoot := t.TempDir()
	handler := New(config.Config{DataRoot: dataRoot, AuthEnabled: false})
	activeDirectory := filepath.Join(dataRoot, "runtime")
	if err := os.MkdirAll(activeDirectory, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(activeDirectory, "active-preset.json"),
		[]byte(`{"bank":0,"slot":0,"generation":77,"liveSceneId":"verse","liveSceneIndex":0,"sceneIds":["verse","solo"]}`), 0o644); err != nil {
		t.Fatal(err)
	}

	stale := httptest.NewRecorder()
	staleRequest := httptest.NewRequest(http.MethodPost,
		"/api/runtime/scenes/solo/recall", strings.NewReader(`{"generation":76,"requestId":"request-stale"}`))
	staleRequest.Header.Set("Content-Type", "application/json")
	handler.ServeHTTP(stale, staleRequest)
	if stale.Code != http.StatusConflict || !bytes.Contains(stale.Body.Bytes(), []byte("stale_scene_generation")) {
		t.Fatalf("stale recall status=%d body=%s", stale.Code, stale.Body.String())
	}

	accepted := httptest.NewRecorder()
	acceptedRequest := httptest.NewRequest(http.MethodPost,
		"/api/runtime/scenes/solo/recall", strings.NewReader(`{"generation":77,"requestId":"request-current"}`))
	acceptedRequest.Header.Set("Content-Type", "application/json")
	handler.ServeHTTP(accepted, acceptedRequest)
	if accepted.Code != http.StatusAccepted {
		t.Fatalf("recall status=%d body=%s", accepted.Code, accepted.Body.String())
	}
	entries, err := os.ReadDir(filepath.Join(activeDirectory, "live-commands"))
	if err != nil || len(entries) != 1 {
		t.Fatalf("live commands=%v error=%v", entries, err)
	}
	if durable, err := os.ReadDir(filepath.Join(activeDirectory, "commands")); err == nil && len(durable) != 0 {
		t.Fatalf("unexpected durable scene commands=%v", durable)
	}
}

func TestDeviceReportsWhetherStoredPresetMatchesActiveRevision(t *testing.T) {
	dataRoot := t.TempDir()
	handler := New(config.Config{DataRoot: dataRoot, AuthEnabled: false})
	preset := map[string]any{
		"version": float64(1), "name": "Revision", "routing": "serial",
		"global": map[string]any{"inputGainDb": float64(0), "outputGainDb": float64(0), "safetyLimitDb": float64(-1)},
		"blocks": []any{},
	}
	body, _ := json.Marshal(preset)
	save := httptest.NewRecorder()
	handler.ServeHTTP(save, httptest.NewRequest(http.MethodPut, "/api/presets/banks/2/slots/1", bytes.NewReader(body)))
	if save.Code != http.StatusOK {
		t.Fatalf("save status=%d body=%s", save.Code, save.Body.String())
	}
	if err := os.MkdirAll(filepath.Join(dataRoot, "runtime"), 0o755); err != nil {
		t.Fatal(err)
	}
	var saved struct{ Revision string }
	if err := json.Unmarshal(save.Body.Bytes(), &saved); err != nil || saved.Revision == "" {
		t.Fatalf("save revision: %v", err)
	}
	active := fmt.Sprintf(`{"bank":2,"slot":1,"generation":91,"revision":%q}`, saved.Revision)
	if err := os.WriteFile(filepath.Join(dataRoot, "runtime", "active-preset.json"), []byte(active), 0o644); err != nil {
		t.Fatal(err)
	}
	status := httptest.NewRecorder()
	handler.ServeHTTP(status, httptest.NewRequest(http.MethodGet, "/api/device", nil))
	if status.Code != http.StatusOK || !bytes.Contains(status.Body.Bytes(), []byte(`"storedRevisionMatches":true`)) {
		t.Fatalf("device status=%d body=%s", status.Code, status.Body.String())
	}

	preset["name"] = "Saved after apply"
	body, _ = json.Marshal(preset)
	handler.ServeHTTP(httptest.NewRecorder(), httptest.NewRequest(http.MethodPut, "/api/presets/banks/2/slots/1", bytes.NewReader(body)))
	status = httptest.NewRecorder()
	handler.ServeHTTP(status, httptest.NewRequest(http.MethodGet, "/api/device", nil))
	if bytes.Contains(status.Body.Bytes(), []byte(`"storedRevisionMatches":true`)) {
		t.Fatalf("stale revision still matched: %s", status.Body.String())
	}
}

func assertQueuedCommand(t *testing.T, dataRoot, commandType string) {
	t.Helper()
	entries, err := os.ReadDir(filepath.Join(dataRoot, "runtime", "commands"))
	if err != nil {
		t.Fatal(err)
	}
	for _, entry := range entries {
		body, err := os.ReadFile(filepath.Join(dataRoot, "runtime", "commands", entry.Name()))
		if err != nil {
			t.Fatal(err)
		}
		if bytes.Contains(body, []byte(`"type":"`+commandType+`"`)) {
			return
		}
	}
	t.Fatalf("missing queued command %q", commandType)
}

func TestDuplicateUploadReturnsConflict(t *testing.T) {
	handler := New(config.Config{DataRoot: t.TempDir(), AuthEnabled: false})
	for range 2 {
		body := &bytes.Buffer{}
		writer := multipart.NewWriter(body)
		part, err := writer.CreateFormFile("file", "same.nam")
		if err != nil {
			t.Fatal(err)
		}
		_, _ = part.Write([]byte("nam"))
		_ = writer.Close()
		request := httptest.NewRequest(http.MethodPost, "/api/assets/models", body)
		request.Header.Set("Content-Type", writer.FormDataContentType())
		response := httptest.NewRecorder()
		handler.ServeHTTP(response, request)
		if response.Code == http.StatusCreated {
			continue
		}
		if response.Code != http.StatusConflict {
			t.Fatalf("duplicate status=%d body=%s", response.Code, response.Body.String())
		}
	}
}

func TestRenameAssetUpdatesSavedPresetReferences(t *testing.T) {
	dataRoot := t.TempDir()
	handler := New(config.Config{DataRoot: dataRoot, AuthEnabled: false})
	body := &bytes.Buffer{}
	writer := multipart.NewWriter(body)
	part, err := writer.CreateFormFile("file", "raw capture.nam")
	if err != nil {
		t.Fatal(err)
	}
	_, _ = part.Write([]byte("nam"))
	_ = writer.Close()
	upload := httptest.NewRecorder()
	uploadRequest := httptest.NewRequest(http.MethodPost, "/api/assets/models", body)
	uploadRequest.Header.Set("Content-Type", writer.FormDataContentType())
	handler.ServeHTTP(upload, uploadRequest)
	if upload.Code != http.StatusCreated {
		t.Fatalf("upload status=%d body=%s", upload.Code, upload.Body.String())
	}

	preset := []byte(`{"version":1,"name":"Uses model","routing":"serial","global":{},"blocks":[{"id":"nam-1","type":"nam","enabled":true,"asset":"models/raw_capture.nam","params":{}}]}`)
	save := httptest.NewRecorder()
	handler.ServeHTTP(save, httptest.NewRequest(http.MethodPut, "/api/presets/banks/2/slots/1", bytes.NewReader(preset)))
	if save.Code != http.StatusOK {
		t.Fatalf("save status=%d body=%s", save.Code, save.Body.String())
	}

	rename := httptest.NewRecorder()
	handler.ServeHTTP(rename, httptest.NewRequest(http.MethodPatch, "/api/assets/models/raw_capture.nam", bytes.NewBufferString(`{"filename":"01-Clean.nam"}`)))
	if rename.Code != http.StatusOK || !bytes.Contains(rename.Body.Bytes(), []byte(`"updatedPresetCount":1`)) {
		t.Fatalf("rename status=%d body=%s", rename.Code, rename.Body.String())
	}
	get := httptest.NewRecorder()
	handler.ServeHTTP(get, httptest.NewRequest(http.MethodGet, "/api/presets/banks/2/slots/1", nil))
	if get.Code != http.StatusOK || !bytes.Contains(get.Body.Bytes(), []byte("models/01-Clean.nam")) {
		t.Fatalf("preset after rename status=%d body=%s", get.Code, get.Body.String())
	}
	if _, err := os.Stat(filepath.Join(dataRoot, "models", "01-Clean.nam")); err != nil {
		t.Fatal(err)
	}
}

func TestAssetUsageReportsPresetsPerAsset(t *testing.T) {
	handler := New(config.Config{DataRoot: t.TempDir(), AuthEnabled: false})
	preset := []byte(`{"version":1,"name":"Uses model","routing":"serial","global":{},"blocks":[{"id":"nam-1","type":"nam","enabled":true,"asset":"models/clean.nam","params":{}}]}`)
	save := httptest.NewRecorder()
	handler.ServeHTTP(save, httptest.NewRequest(http.MethodPut, "/api/presets/banks/2/slots/1", bytes.NewReader(preset)))
	if save.Code != http.StatusOK {
		t.Fatalf("save status=%d body=%s", save.Code, save.Body.String())
	}

	recorder := httptest.NewRecorder()
	handler.ServeHTTP(recorder, httptest.NewRequest(http.MethodGet, "/api/assets/usage", nil))
	if recorder.Code != http.StatusOK {
		t.Fatalf("usage status=%d body=%s", recorder.Code, recorder.Body.String())
	}
	var body struct {
		Usage []struct {
			Path    string `json:"path"`
			Presets []struct {
				Bank int    `json:"bank"`
				Slot int    `json:"slot"`
				Name string `json:"name"`
			} `json:"presets"`
		} `json:"usage"`
	}
	if err := json.Unmarshal(recorder.Body.Bytes(), &body); err != nil {
		t.Fatal(err)
	}
	if len(body.Usage) != 1 || body.Usage[0].Path != "models/clean.nam" || len(body.Usage[0].Presets) != 1 {
		t.Fatalf("usage = %s", recorder.Body.String())
	}
	if got := body.Usage[0].Presets[0]; got.Bank != 2 || got.Slot != 1 || got.Name != "Uses model" {
		t.Fatalf("usage preset = %#v", got)
	}
}

func TestNestedNAMLibraryRoutes(t *testing.T) {
	handler := New(config.Config{DataRoot: t.TempDir(), AuthEnabled: false})
	var body bytes.Buffer
	writer := multipart.NewWriter(&body)
	if err := writer.WriteField("relativePath", "Pack #1/Snapshots/lead.NAM"); err != nil {
		t.Fatal(err)
	}
	part, err := writer.CreateFormFile("file", "lead.NAM")
	if err != nil {
		t.Fatal(err)
	}
	_, _ = part.Write([]byte("{}"))
	_ = writer.Close()
	upload := httptest.NewRequest(http.MethodPost, "/api/assets/models", &body)
	upload.Header.Set("Content-Type", writer.FormDataContentType())
	recorder := httptest.NewRecorder()
	handler.ServeHTTP(recorder, upload)
	if recorder.Code != http.StatusCreated {
		t.Fatalf("upload status=%d body=%s", recorder.Code, recorder.Body.String())
	}
	asset := "/api/assets/models/Pack%20%231%2FSnapshots%2Flead.NAM"
	for _, test := range []struct {
		method, route, body string
		status              int
		contains            string
	}{
		{http.MethodPatch, asset, `{"library":{"displayName":"Lead","favorite":true,"revision":0}}`, http.StatusOK, `"updated":true`},
		{http.MethodPatch, asset, `{"library":{"favorite":false,"revision":0}}`, http.StatusConflict, "asset_library_conflict"},
		{http.MethodGet, "/api/assets/models", "", http.StatusOK, `"favoriteRank":1`},
		{http.MethodDelete, asset, "", http.StatusNoContent, ""},
	} {
		recorder := httptest.NewRecorder()
		handler.ServeHTTP(recorder, httptest.NewRequest(test.method, test.route, bytes.NewBufferString(test.body)))
		if recorder.Code != test.status || !bytes.Contains(recorder.Body.Bytes(), []byte(test.contains)) {
			t.Fatalf("%s %s status=%d body=%s", test.method, test.route, recorder.Code, recorder.Body.String())
		}
	}
}

func TestBackupRestoreWithReadOnlyDataRootParent(t *testing.T) {
	parent := t.TempDir()
	root := filepath.Join(parent, "data")
	if err := os.MkdirAll(filepath.Join(root, "models"), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(root, "models", "amp.nam"), []byte("{}"), 0o644); err != nil {
		t.Fatal(err)
	}
	// The upload must not use the system temporary directory, which is a RAM
	// disk on the pedal. A padded entry makes the archive larger than the part
	// of a form that net/http keeps in memory.
	padding := make([]byte, 33<<20)
	if _, err := rand.Read(padding); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(root, "models", "large.nam"), padding, 0o644); err != nil {
		t.Fatal(err)
	}
	t.Setenv("TMPDIR", filepath.Join(parent, "missing"))
	handler := New(config.Config{DataRoot: root})
	exported := httptest.NewRecorder()
	handler.ServeHTTP(exported, httptest.NewRequest(http.MethodGet, "/api/backup", nil))
	if exported.Code != http.StatusOK {
		t.Fatalf("export status = %d", exported.Code)
	}
	if err := os.Remove(filepath.Join(root, "models", "amp.nam")); err != nil {
		t.Fatal(err)
	}
	if err := os.Chmod(parent, 0o555); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = os.Chmod(parent, 0o755) })

	var body bytes.Buffer
	writer := multipart.NewWriter(&body)
	part, err := writer.CreateFormFile("file", "backup.zip")
	if err != nil {
		t.Fatal(err)
	}
	if _, err := part.Write(exported.Body.Bytes()); err != nil {
		t.Fatal(err)
	}
	if err := writer.Close(); err != nil {
		t.Fatal(err)
	}
	request := httptest.NewRequest(http.MethodPost, "/api/backup/restore", &body)
	request.Header.Set("Content-Type", writer.FormDataContentType())
	response := httptest.NewRecorder()
	handler.ServeHTTP(response, request)
	if response.Code != http.StatusOK {
		t.Fatalf("restore status = %d body = %s", response.Code, response.Body)
	}
	if _, err := os.Stat(filepath.Join(root, "models", "amp.nam")); err != nil {
		t.Fatalf("the restored model is missing: %v", err)
	}
}

func assetUpload(t *testing.T, handler http.Handler, filename string, size int, fields map[string]string) *httptest.ResponseRecorder {
	t.Helper()
	var body bytes.Buffer
	writer := multipart.NewWriter(&body)
	part, err := writer.CreateFormFile("file", filename)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := part.Write(make([]byte, size)); err != nil {
		t.Fatal(err)
	}
	for name, value := range fields {
		if err := writer.WriteField(name, value); err != nil {
			t.Fatal(err)
		}
	}
	if err := writer.Close(); err != nil {
		t.Fatal(err)
	}
	request := httptest.NewRequest(http.MethodPost, "/api/assets/models", &body)
	request.Header.Set("Content-Type", writer.FormDataContentType())
	response := httptest.NewRecorder()
	handler.ServeHTTP(response, request)
	return response
}

func TestAssetUploadHasSizeLimit(t *testing.T) {
	root := t.TempDir()
	handler := New(config.Config{DataRoot: root})
	response := assetUpload(t, handler, "large.nam", maxAssetBytes+1, nil)
	if response.Code != http.StatusRequestEntityTooLarge {
		t.Fatalf("status = %d body = %s", response.Code, response.Body)
	}
	if _, err := os.Stat(filepath.Join(root, "models", "large.nam")); !os.IsNotExist(err) {
		t.Fatalf("the rejected file was stored: %v", err)
	}
}

func TestAssetUploadDoesNotUseSystemTempDirectory(t *testing.T) {
	root := t.TempDir()
	t.Setenv("TMPDIR", filepath.Join(root, "missing"))
	handler := New(config.Config{DataRoot: root})
	response := assetUpload(t, handler, "relative-path-upload", 40<<20, map[string]string{"relativePath": "Pack/amp.nam", "overwrite": "false"})
	if response.Code != http.StatusCreated {
		t.Fatalf("status = %d body = %s", response.Code, response.Body)
	}
	if _, err := os.Stat(filepath.Join(root, "models", "Pack", "amp.nam")); err != nil {
		t.Fatal(err)
	}
}

// The manager sends relativePath after the file. If that field is missing, the
// upload must fail and not select another name.
func TestAssetUploadWithoutRelativePathIsRejected(t *testing.T) {
	handler := New(config.Config{DataRoot: t.TempDir()})
	if response := assetUpload(t, handler, "relative-path-upload", 10, nil); response.Code != http.StatusBadRequest {
		t.Fatalf("status = %d body = %s", response.Code, response.Body)
	}
}

func TestAssetUploadQueryOptions(t *testing.T) {
	root := t.TempDir()
	handler := New(config.Config{DataRoot: root})
	withQuery := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		r.URL.RawQuery = "relativePath=Pack/amp.nam&overwrite=true"
		handler.ServeHTTP(w, r)
	})
	for i, fields := range []map[string]string{nil, {"overwrite": "false", "relativePath": "other.nam"}} {
		response := assetUpload(t, withQuery, "flat.nam", i+1, fields)
		if response.Code != http.StatusCreated {
			t.Fatalf("status %d: %s", response.Code, response.Body.String())
		}
		if info, err := os.Stat(filepath.Join(root, "models/Pack/amp.nam")); err != nil || info.Size() != int64(i+1) {
			t.Fatalf("unexpected model %v %v", info, err)
		}
	}
}

func TestPedalAdvancedSettings(t *testing.T) {
	root := t.TempDir()
	rebootPath := filepath.Join(root, "reboot")
	marker := filepath.Join(root, "reboot-called")
	if err := os.WriteFile(rebootPath, []byte(`#!/bin/sh
> "$0-called"
`), 0o700); err != nil {
		t.Fatal(err)
	}
	publicKey, _, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	keyPath := filepath.Join(root, "update.pub")
	if err := os.WriteFile(keyPath, []byte(base64.StdEncoding.EncodeToString(publicKey)), 0o600); err != nil {
		t.Fatal(err)
	}
	handler := New(config.Config{DataRoot: root, UpdatePublicKey: keyPath, RebootExecutable: rebootPath})
	call := func(method, path, body, remote, origin string) *httptest.ResponseRecorder {
		req := httptest.NewRequest(method, "http://127.0.0.1"+path, strings.NewReader(body))
		req.RemoteAddr = remote
		req.Header.Set("X-Ardor-Device-UI", "1")
		req.Header.Set("Content-Type", "application/json")
		if origin != "" {
			req.Header.Set("Origin", origin)
		}
		res := httptest.NewRecorder()
		handler.ServeHTTP(res, req)
		return res
	}
	betaPath := "/api/system/update/beta"
	if res := call(http.MethodPut, betaPath, `{"enabled":true}`, "192.0.2.4:1234", ""); res.Code != http.StatusForbidden {
		t.Fatalf("LAN beta preference request was accepted: %d", res.Code)
	}
	if res := call(http.MethodPut, betaPath, `{}`, "127.0.0.1:1234", ""); res.Code != http.StatusBadRequest {
		t.Fatalf("missing beta preference: %d %s", res.Code, res.Body)
	}
	if res := call(http.MethodPut, betaPath, `{"enabled":true}`, "127.0.0.1:1234", ""); res.Code != http.StatusOK ||
		!strings.Contains(res.Body.String(), `"betaEnabled":true`) {
		t.Fatalf("set beta preference: %d %s", res.Code, res.Body)
	}
	reboot := func(remote, origin string) *httptest.ResponseRecorder {
		return call(http.MethodPost, "/api/system/reboot", "", remote, origin)
	}
	for _, res := range []*httptest.ResponseRecorder{
		reboot("192.0.2.4:1234", ""), reboot("127.0.0.1:1234", "http://127.0.0.1"),
	} {
		if res.Code != http.StatusForbidden {
			t.Fatalf("reboot request outside the pedal UI: %d", res.Code)
		}
	}
	operationDir := filepath.Join(root, "system", "update")
	if err := os.MkdirAll(operationDir, 0o700); err != nil {
		t.Fatal(err)
	}
	operationPath := filepath.Join(operationDir, "operation.json")
	if err := os.WriteFile(operationPath, []byte(`{"state":"validating"}`), 0o600); err != nil {
		t.Fatal(err)
	}
	if res := reboot("127.0.0.1:1234", ""); res.Code != http.StatusConflict {
		t.Fatalf("reboot during OTA: %d %s", res.Code, res.Body)
	}
	if _, err := os.Stat(marker); !os.IsNotExist(err) {
		t.Fatalf("reboot command ran during a rejected request: %v", err)
	}
	if err := os.WriteFile(operationPath, []byte(`{"state":"idle"}`), 0o600); err != nil {
		t.Fatal(err)
	}
	res := reboot("127.0.0.1:1234", "")
	if res.Code != http.StatusAccepted || !strings.Contains(res.Body.String(), `"state":"rebooting"`) {
		t.Fatalf("pedal reboot request: %d %s", res.Code, res.Body)
	}
	if _, err := os.Stat(marker); err != nil {
		t.Fatalf("reboot command did not run: %v", err)
	}
}
