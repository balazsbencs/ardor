//go:build !linux

package timesync

import (
	"errors"
	"time"
)

// setClock keeps the clock of a development computer unchanged.
func setClock(time.Time) error {
	return errors.New("the clock can only be set on Linux")
}
