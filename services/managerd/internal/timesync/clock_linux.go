package timesync

import (
	"time"

	"golang.org/x/sys/unix"
)

func setClock(clock time.Time) error {
	return unix.ClockSettime(unix.CLOCK_REALTIME, &unix.Timespec{Sec: clock.Unix(), Nsec: int64(clock.Nanosecond())})
}
