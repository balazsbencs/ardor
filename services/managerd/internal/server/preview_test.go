package server

import (
	"bufio"
	"context"
	"encoding/json"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"ardor.local/managerd/internal/config"
	"github.com/coder/websocket"
)

func TestPreviewRejectsForeignOrigin(t *testing.T) {
	handler := New(config.Config{DataRoot: t.TempDir()})
	response := httptest.NewRecorder()
	request := httptest.NewRequest("GET", "http://127.0.0.1/api/runtime/preview", nil)
	request.Header.Set("Origin", "https://unrelated.example")
	handler.ServeHTTP(response, request)
	if response.Code != http.StatusForbidden {
		t.Fatalf("status = %d", response.Code)
	}
}

// socketRoot returns a directory with a short path. A Unix socket path has a
// limit of about 100 characters, and the test directory of macOS is longer.
func socketRoot(t *testing.T) string {
	t.Helper()
	root, err := os.MkdirTemp("/tmp", "ardor-")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = os.RemoveAll(root) })
	return root
}

func TestPreviewBridgesAcknowledgementsAndDisconnectsRuntime(t *testing.T) {
	root := socketRoot(t)
	if err := os.MkdirAll(filepath.Join(root, "runtime"), 0700); err != nil {
		t.Fatal(err)
	}
	listener, err := net.Listen("unix", filepath.Join(root, "runtime/preview.sock"))
	if err != nil {
		t.Fatal(err)
	}
	defer listener.Close()
	finished := make(chan error, 1)
	go func() {
		runtime, err := listener.Accept()
		if err != nil {
			finished <- err
			return
		}
		defer runtime.Close()
		scanner := bufio.NewScanner(runtime)
		for scanner.Scan() {
			var request map[string]any
			if err := json.Unmarshal(scanner.Bytes(), &request); err != nil {
				finished <- err
				return
			}
			body, _ := json.Marshal(map[string]any{"type": "applied", "requestId": request["requestId"], "sequence": request["sequence"]})
			if _, err := runtime.Write(append(body, '\n')); err != nil {
				finished <- err
				return
			}
		}
		finished <- scanner.Err()
	}()
	server := httptest.NewServer(New(config.Config{DataRoot: root}))
	defer server.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	socket, _, err := websocket.Dial(ctx, "ws"+strings.TrimPrefix(server.URL, "http")+"/api/runtime/preview",
		&websocket.DialOptions{HTTPHeader: http.Header{"Origin": []string{server.URL}}})
	if err != nil {
		t.Fatal(err)
	}
	defer socket.CloseNow()
	if err := socket.Write(ctx, websocket.MessageText, []byte(`{"type":"authenticate"}`)); err != nil {
		t.Fatal(err)
	}
	if err := socket.Write(ctx, websocket.MessageText, []byte(`{"type":"update","requestId":"one","sequence":17}`)); err != nil {
		t.Fatal(err)
	}
	_, body, err := socket.Read(ctx)
	if err != nil {
		t.Fatal(err)
	}
	var reply struct {
		Sequence  int
		RequestID string
	}
	if err := json.Unmarshal(body, &reply); err != nil {
		t.Fatal(err)
	}
	if reply.Sequence != 17 || reply.RequestID != "one" {
		t.Fatalf("reply = %s", body)
	}
	socket.CloseNow()
	select {
	case err := <-finished:
		if err != nil {
			t.Fatal(err)
		}
	case <-ctx.Done():
		t.Fatal("WebSocket disconnect did not close the runtime session")
	}
}

func TestPreviewRequiresLocalAuthentication(t *testing.T) {
	root := t.TempDir()
	server := httptest.NewServer(New(config.Config{DataRoot: root, AuthEnabled: true}))
	defer server.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	socket, _, err := websocket.Dial(ctx, "ws"+strings.TrimPrefix(server.URL, "http")+"/api/runtime/preview",
		&websocket.DialOptions{HTTPHeader: http.Header{"Origin": []string{server.URL}}})
	if err != nil {
		t.Fatal(err)
	}
	defer socket.CloseNow()
	_ = socket.Write(ctx, websocket.MessageText, []byte(`{"type":"authenticate","token":"invalid"}`))
	_, _, err = socket.Read(ctx)
	if websocket.CloseStatus(err) != websocket.StatusPolicyViolation {
		t.Fatalf("close = %v", err)
	}
}
