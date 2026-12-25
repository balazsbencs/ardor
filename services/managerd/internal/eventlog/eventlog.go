// Package eventlog keeps the messages of the manager after a crash or a power
// cycle. The init script sends the output to /dev/null, so they were lost.
package eventlog

import (
	"context"
	"errors"
	"io"
	"os"
	"path/filepath"
	"time"
)

// MaxBytes is the size that moves the messages to "<path>.1".
const MaxBytes = 512 << 10

// Discarded reports whether the file is /dev/null.
func Discarded(file *os.File) bool {
	current, err := file.Stat()
	if err != nil {
		return false
	}
	null, err := os.Stat(os.DevNull)
	return err == nil && os.SameFile(current, null)
}

// Start sends the standard error output of this process and of its child
// processes to path. It keeps a visible output unchanged. It reports whether
// the log is active.
func Start(path string) (bool, error) {
	if !Discarded(os.Stderr) {
		return false, nil
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o750); err != nil {
		return false, err
	}
	file, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_APPEND, 0o640)
	if err != nil {
		return false, err
	}
	defer file.Close()
	err = redirectStderr(file)
	return err == nil, err
}

// Limit checks the size of the log each interval until ctx ends.
func Limit(ctx context.Context, path string, maxBytes int64, interval time.Duration) {
	ticker := time.NewTicker(interval)
	defer ticker.Stop()
	for {
		// The next check tries again. An error message would only fill the log.
		_ = rotate(path, maxBytes)
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
		}
	}
}

// rotate copies the messages and then empties the file, because the supervisor
// and the server have the same file open.
func rotate(path string, maxBytes int64) error {
	info, err := os.Stat(path)
	if err != nil || info.Size() < maxBytes {
		return err
	}
	source, err := os.Open(path)
	if err != nil {
		return err
	}
	defer source.Close()
	target, err := os.OpenFile(path+".1", os.O_WRONLY|os.O_CREATE|os.O_TRUNC, 0o640)
	if err != nil {
		return errors.Join(err, os.Truncate(path, 0))
	}
	// Snapshot only the newest bytes, even after a burst between checks.
	_, copyErr := io.Copy(target, io.NewSectionReader(source, info.Size()-maxBytes, maxBytes))
	return errors.Join(copyErr, target.Close(), os.Truncate(path, 0))
}
