//go:build !linux

package supervise

import "os/exec"

func stopWithParent(*exec.Cmd) {}
