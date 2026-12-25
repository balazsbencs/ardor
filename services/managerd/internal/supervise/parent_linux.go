package supervise

import (
	"os/exec"
	"syscall"
)

// stopWithParent stops the server if the supervisor is killed. The server would
// otherwise keep the network port, and the next start could not use it.
func stopWithParent(command *exec.Cmd) {
	command.SysProcAttr = &syscall.SysProcAttr{Pdeathsig: syscall.SIGTERM}
}
