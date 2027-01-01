package upload

import (
	"bytes"
	"errors"
	"io"
	"mime/multipart"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"testing/iotest"
)

func request(t *testing.T, file []byte, fields map[string]string) *http.Request {
	t.Helper()
	var body bytes.Buffer
	writer := multipart.NewWriter(&body)
	if file != nil {
		part, err := writer.CreateFormFile("file", "amp.nam")
		if err != nil {
			t.Fatal(err)
		}
		if _, err := part.Write(file); err != nil {
			t.Fatal(err)
		}
	}
	for name, value := range fields {
		if err := writer.WriteField(name, value); err != nil {
			t.Fatal(err)
		}
	}
	if err := writer.Close(); err != nil {
		t.Fatal(err)
	}
	r := httptest.NewRequest(http.MethodPost, "/", &body)
	r.Header.Set("Content-Type", writer.FormDataContentType())
	return r
}

// truncate stops the connection immediately after the marker. As in a real
// server, the body then returns io.ErrUnexpectedEOF and not io.EOF.
func truncate(t *testing.T, r *http.Request, marker string) *http.Request {
	t.Helper()
	body, err := io.ReadAll(r.Body)
	if err != nil {
		t.Fatal(err)
	}
	index := bytes.Index(body, []byte(marker))
	if index < 0 {
		t.Fatalf("marker %q not found", marker)
	}
	r.Body = io.NopCloser(io.MultiReader(bytes.NewReader(body[:index+len(marker)]), iotest.ErrReader(io.ErrUnexpectedEOF)))
	return r
}

func assertEmpty(t *testing.T, dir string) {
	t.Helper()
	entries, err := os.ReadDir(dir)
	if err != nil {
		t.Fatal(err)
	}
	if len(entries) != 0 {
		t.Fatalf("staged files remain: %v", entries)
	}
}

func TestReceiveStagesFileAndFieldsInDirectory(t *testing.T) {
	dir := t.TempDir()
	form, err := Receive(httptest.NewRecorder(), request(t, []byte("model"), map[string]string{"overwrite": "true"}), dir, 5)
	if err != nil {
		t.Fatal(err)
	}
	if filepath.Dir(form.File.Name()) != dir || form.Filename != "amp.nam" || form.Size != 5 || form.Value("overwrite") != "true" {
		t.Fatalf("form = %+v", form)
	}
	if body, err := io.ReadAll(form.File); err != nil || string(body) != "model" {
		t.Fatalf("body = %q err = %v", body, err)
	}
	if err := form.Close(); err != nil {
		t.Fatal(err)
	}
	assertEmpty(t, dir)
}

func TestReceiveDoesNotUseSystemTempDirectory(t *testing.T) {
	t.Setenv("TMPDIR", filepath.Join(t.TempDir(), "missing"))
	large := bytes.Repeat([]byte("x"), 40<<20)
	if _, _, err := request(t, large, nil).FormFile("file"); err == nil {
		t.Fatal("FormFile did not use the system temporary directory; this test proves nothing")
	}
	form, err := Receive(httptest.NewRecorder(), request(t, large, nil), t.TempDir(), 64<<20)
	if err != nil {
		t.Fatal(err)
	}
	defer form.Close()
	if form.Size != int64(len(large)) {
		t.Fatalf("size = %d", form.Size)
	}
}

func TestReceiveRejectsBadForms(t *testing.T) {
	tooMany := map[string]string{}
	for i := range maxFields + 1 {
		tooMany[strings.Repeat("f", i+1)] = "v"
	}
	notMultipart := httptest.NewRequest(http.MethodPost, "/", strings.NewReader("{}"))
	inHeader := truncate(t, request(t, []byte("model"), nil), "Content-Disposition")
	inFile := truncate(t, request(t, []byte("model"), nil), "mod")
	inNextPart := truncate(t, request(t, []byte("model"), map[string]string{"overwrite": "true"}), `name="overwrite"`)
	for name, test := range map[string]struct {
		request *http.Request
		want    error
	}{
		"file above the limit":         {request(t, []byte("123456"), nil), ErrTooLarge},
		"body far above the limit":     {request(t, bytes.Repeat([]byte("x"), 1<<20), nil), ErrTooLarge},
		"no file":                      {request(t, nil, map[string]string{"overwrite": "true"}), ErrMissingFile},
		"not a multipart form":         {notMultipart, ErrMissingFile},
		"field too long":               {request(t, []byte("a"), map[string]string{"x": strings.Repeat("y", maxFieldBytes+1)}), nil},
		"too many fields":              {request(t, []byte("a"), tooMany), nil},
		"connection stops in a header": {inHeader, nil},
		"connection stops in the file": {inFile, io.ErrUnexpectedEOF},
		"connection stops after file":  {inNextPart, nil},
	} {
		t.Run(name, func(t *testing.T) {
			dir := t.TempDir()
			form, err := Receive(httptest.NewRecorder(), test.request, dir, 5)
			if err == nil || form != nil {
				t.Fatalf("form = %v err = %v", form, err)
			}
			if test.want != nil && !errors.Is(err, test.want) {
				t.Fatalf("err = %v, want %v", err, test.want)
			}
			if test.want == nil && (errors.Is(err, ErrStorage) || errors.Is(err, ErrTooLarge)) {
				t.Fatalf("a broken form gave the wrong class of error: %v", err)
			}
			assertEmpty(t, dir)
		})
	}
}

func TestReceiveReportsStorageFailure(t *testing.T) {
	_, err := Receive(httptest.NewRecorder(), request(t, []byte("a"), nil), filepath.Join(t.TempDir(), "missing"), 5)
	if !errors.Is(err, ErrStorage) {
		t.Fatalf("err = %v", err)
	}
}

func TestRemoveStaleKeepsOtherFiles(t *testing.T) {
	dir := t.TempDir()
	for _, name := range []string{tempPrefix + "1", "keep.json"} {
		if err := os.WriteFile(filepath.Join(dir, name), nil, 0o600); err != nil {
			t.Fatal(err)
		}
	}
	if err := RemoveStale(dir); err != nil {
		t.Fatal(err)
	}
	entries, err := os.ReadDir(dir)
	if err != nil || len(entries) != 1 || entries[0].Name() != "keep.json" {
		t.Fatalf("entries = %v err = %v", entries, err)
	}
	if err := RemoveStale(filepath.Join(dir, "missing")); err != nil {
		t.Fatal(err)
	}
}
