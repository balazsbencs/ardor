//go:build !linux

package eventlog

import (
	"errors"
	"os"
)

func redirectStderr(*os.File) error {
	return errors.New("the event log is only available on Linux")
}
