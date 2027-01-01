package eventlog

import (
	"os"

	"golang.org/x/sys/unix"
)

func redirectStderr(file *os.File) error {
	return unix.Dup3(int(file.Fd()), int(os.Stderr.Fd()), 0)
}
