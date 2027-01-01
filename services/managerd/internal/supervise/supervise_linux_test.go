package supervise

import (
	"path/filepath"
	"testing"
)

func TestServerStopsWhenSupervisorIsKilled(t *testing.T) {
	logPath := filepath.Join(t.TempDir(), "log")
	supervisor := helper("supervisor", logPath)
	if err := supervisor.Start(); err != nil {
		t.Fatal(err)
	}
	waitFor(t, logPath, "start", 1)
	if err := supervisor.Process.Kill(); err != nil {
		t.Fatal(err)
	}
	_ = supervisor.Wait()
	waitFor(t, logPath, "stop", 1)
}
