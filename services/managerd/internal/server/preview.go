package server

import (
	"bufio"
	"context"
	"encoding/json"
	"net"
	"net/http"
	"path/filepath"
	"time"

	"ardor.local/managerd/internal/config"
	"ardor.local/managerd/internal/localauth"
	"github.com/coder/websocket"
)

// Preview is a local interactive operation. Cloud jobs never dispatch this route.
func previewWebSocket(cfg config.Config, auth *localauth.Store) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		if !requireLocalOrigin(w, r) {
			return
		}
		// Origin has been checked against the existing local-origin policy.
		socket, err := websocket.Accept(w, r, &websocket.AcceptOptions{InsecureSkipVerify: true})
		if err != nil {
			return
		}
		defer socket.CloseNow()
		socket.SetReadLimit(256 << 10)
		handshake, cancel := context.WithTimeout(r.Context(), 3*time.Second)
		kind, body, err := socket.Read(handshake)
		cancel()
		if err != nil || kind != websocket.MessageText {
			return
		}
		var credentials struct {
			Type  string `json:"type"`
			Token string `json:"token"`
		}
		if json.Unmarshal(body, &credentials) != nil || credentials.Type != "authenticate" {
			_ = socket.Close(websocket.StatusPolicyViolation, "Authentication message required")
			return
		}
		authenticated := r.Clone(r.Context())
		authenticated.Header = r.Header.Clone()
		if credentials.Token != "" {
			authenticated.Header.Set("Authorization", "Bearer "+credentials.Token)
		}
		if cfg.AuthEnabled {
			if _, ok := authenticateRequest(authenticated, auth); !ok {
				_ = socket.Close(websocket.StatusPolicyViolation, "Local sign-in is required")
				return
			}
		}
		dialer := net.Dialer{Timeout: time.Second}
		runtime, err := dialer.DialContext(r.Context(), "unix", filepath.Join(cfg.ResolvedRuntimeDir(), "preview.sock"))
		if err != nil {
			_ = socket.Close(websocket.StatusTryAgainLater, "Live preview runtime is unavailable")
			return
		}
		defer runtime.Close()
		scanner := bufio.NewScanner(runtime)
		scanner.Buffer(make([]byte, 8192), 256<<10)
		for {
			operation, cancel := context.WithTimeout(r.Context(), 4*time.Second)
			kind, body, err := socket.Read(operation)
			if err != nil || kind != websocket.MessageText {
				cancel()
				return
			}
			if cfg.AuthEnabled {
				if _, ok := authenticateRequest(authenticated, auth); !ok {
					cancel()
					_ = socket.Close(websocket.StatusPolicyViolation, "Local session expired")
					return
				}
			}
			// A single outstanding command bounds memory and ties every reply to a request.
			var request map[string]json.RawMessage
			if json.Unmarshal(body, &request) != nil {
				cancel()
				return
			}
			compact, err := json.Marshal(request)
			if err != nil {
				cancel()
				return
			}
			_ = runtime.SetDeadline(time.Now().Add(2 * time.Second))
			if _, err := runtime.Write(append(compact, '\n')); err != nil {
				cancel()
				return
			}
			if !scanner.Scan() {
				cancel()
				return
			}
			err = socket.Write(operation, websocket.MessageText, scanner.Bytes())
			cancel()
			if err != nil {
				return
			}
		}
	}
}
