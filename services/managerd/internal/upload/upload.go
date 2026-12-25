// Package upload streams multipart uploads to the data partition.
//
// http.Request.FormFile keeps large files in os.TempDir. On the pedal that is
// a RAM disk, so a large upload can use the memory of the audio engine.
package upload

import (
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
)

const (
	tempPrefix    = ".upload-stage-"
	maxFieldBytes = 4 << 10
	maxFields     = 16
	// formOverhead permits part headers and form fields in addition to the file.
	formOverhead = 64 << 10
)

var (
	ErrMissingFile = errors.New("the form has no file")
	ErrTooLarge    = errors.New("the upload is larger than the permitted size")
	// ErrStorage marks a failure of the device and not of the request.
	ErrStorage = errors.New("the upload could not be stored")
)

// Form holds one uploaded file and the text fields of a multipart form.
type Form struct {
	File     *os.File
	Filename string
	Size     int64
	fields   map[string]string
}

func (f *Form) Value(name string) string { return f.fields[name] }

// Close removes the staged file.
func (f *Form) Close() error {
	if f.File == nil {
		return nil
	}
	return errors.Join(f.File.Close(), os.Remove(f.File.Name()))
}

// Receive reads the form and stages its "file" part in dir. The caller must
// close the form.
func Receive(w http.ResponseWriter, r *http.Request, dir string, maxFileBytes int64) (form *Form, err error) {
	r.Body = http.MaxBytesReader(w, r.Body, maxFileBytes+formOverhead)
	reader, err := r.MultipartReader()
	if err != nil {
		return nil, fmt.Errorf("%w: %v", ErrMissingFile, err)
	}
	form = &Form{fields: map[string]string{}}
	defer func() {
		if err != nil {
			err = errors.Join(err, form.Close())
			form = nil
		}
	}()
	for {
		part, err := reader.NextPart()
		if err == io.EOF { // A wrapped EOF is a broken form, not its end.
			break
		}
		if err != nil {
			return form, classify(err)
		}
		if part.FormName() == "file" && form.File == nil {
			err = form.stage(part, part.FileName(), dir, maxFileBytes)
		} else {
			err = form.readField(part, part.FormName())
		}
		if err != nil {
			return form, err
		}
	}
	if form.File == nil {
		return form, ErrMissingFile
	}
	return form, nil
}

func (f *Form) stage(src io.Reader, filename, dir string, maxBytes int64) error {
	file, err := os.CreateTemp(dir, tempPrefix+"*")
	if err != nil {
		return fmt.Errorf("%w: %v", ErrStorage, err)
	}
	f.File, f.Filename = file, filename
	source := &errorReader{Reader: io.LimitReader(src, maxBytes+1)}
	f.Size, err = io.Copy(file, source)
	switch {
	case source.err != nil:
		return classify(source.err)
	case err != nil:
		return fmt.Errorf("%w: %v", ErrStorage, err)
	case f.Size > maxBytes:
		return ErrTooLarge
	}
	if _, err := file.Seek(0, io.SeekStart); err != nil {
		return fmt.Errorf("%w: %v", ErrStorage, err)
	}
	return nil
}

func (f *Form) readField(src io.Reader, name string) error {
	if len(f.fields) >= maxFields {
		return errors.New("the form has too many fields")
	}
	value, err := io.ReadAll(io.LimitReader(src, maxFieldBytes+1))
	if err != nil {
		return classify(err)
	}
	if len(value) > maxFieldBytes {
		return fmt.Errorf("form field %q is too long", name)
	}
	f.fields[name] = string(value)
	return nil
}

func classify(err error) error {
	var tooLarge *http.MaxBytesError
	if errors.As(err, &tooLarge) {
		return ErrTooLarge
	}
	return fmt.Errorf("read upload: %w", err)
}

// errorReader records a read error, so that Receive can tell a broken request
// from a full disk.
type errorReader struct {
	io.Reader
	err error
}

func (r *errorReader) Read(buffer []byte) (int, error) {
	n, err := r.Reader.Read(buffer)
	if err != nil && !errors.Is(err, io.EOF) {
		r.err = err
	}
	return n, err
}

// RemoveStale removes staged files that a power loss left in dir. Call it only
// before the server accepts requests.
func RemoveStale(dir string) error {
	entries, err := os.ReadDir(dir)
	if errors.Is(err, os.ErrNotExist) {
		return nil
	}
	if err != nil {
		return err
	}
	var failures []error
	for _, entry := range entries {
		if entry.Type().IsRegular() && strings.HasPrefix(entry.Name(), tempPrefix) {
			failures = append(failures, os.Remove(filepath.Join(dir, entry.Name())))
		}
	}
	return errors.Join(failures...)
}
