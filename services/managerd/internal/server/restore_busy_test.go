package server

import (
	"ardor.local/managerd/internal/config"
	"io"
	"net/http"
	"net/http/httptest"
	"testing"
)

func TestRestoreAdmissionBeforeStaging(t *testing.T) {
	handler := New(config.Config{DataRoot: t.TempDir()})
	reader, writer := io.Pipe()
	defer writer.Close()
	req := httptest.NewRequest(http.MethodPost, "/api/backup/restore", reader)
	req.Header.Set("Content-Type", "multipart/form-data; boundary=archive")
	done := make(chan struct{})
	go func() { defer close(done); defer reader.Close(); handler.ServeHTTP(httptest.NewRecorder(), req) }()
	if _, err := io.WriteString(writer, "--archive\r\n"); err != nil {
		t.Fatal(err)
	}
	// An empty request would fail parsing if it reached the upload reader.
	second := httptest.NewRecorder()
	handler.ServeHTTP(second, httptest.NewRequest(http.MethodPost, "/api/backup/restore", nil))
	writer.Close()
	<-done
	if second.Code != http.StatusConflict {
		t.Fatalf("concurrent restore returned %d", second.Code)
	}
}
