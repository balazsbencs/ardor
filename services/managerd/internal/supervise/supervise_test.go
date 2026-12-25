package supervise

import (
	"bytes"
	"context"
	"fmt"
	"log"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"strings"
	"syscall"
	"testing"
	"time"
)

// TestMain also is the supervised program: the tests start this binary again.
func TestMain(m *testing.M) {
	switch os.Getenv("SUPERVISE_TEST_MODE") {
	case "":
		os.Exit(m.Run())
	case "crash":
		record("start")
		os.Exit(3)
	case "serve":
		signals := make(chan os.Signal, 1)
		signal.Notify(signals, syscall.SIGTERM)
		record("start")
		<-signals
		record("stop")
		os.Exit(0)
	case "ignore":
		signal.Ignore(syscall.SIGTERM)
		record("start")
		time.Sleep(time.Minute)
	case "supervisor":
		_ = Run(context.Background(), Options{}, func() *exec.Cmd { return helper("serve", os.Getenv("SUPERVISE_TEST_LOG")) })
	}
}

func record(event string) {
	file, err := os.OpenFile(os.Getenv("SUPERVISE_TEST_LOG"), os.O_APPEND|os.O_CREATE|os.O_WRONLY, 0o600)
	if err != nil {
		os.Exit(9)
	}
	fmt.Fprintf(file, "%s %d\n", event, os.Getpid())
	file.Close()
}

func helper(mode, logPath string) *exec.Cmd {
	command := exec.Command(os.Args[0])
	command.Env = append(os.Environ(), "SUPERVISE_TEST_MODE="+mode, "SUPERVISE_TEST_LOG="+logPath)
	return command
}

func waitFor(t *testing.T, logPath, event string, count int) string {
	t.Helper()
	for deadline := time.Now().Add(10 * time.Second); time.Now().Before(deadline); time.Sleep(5 * time.Millisecond) {
		body, _ := os.ReadFile(logPath)
		if strings.Count(string(body), event) >= count {
			return string(body)
		}
	}
	t.Fatalf("%q did not occur %d times", event, count)
	return ""
}

func run(t *testing.T, options Options, mode, logPath string) (context.CancelFunc, chan error, *bytes.Buffer) {
	t.Helper()
	ctx, cancel := context.WithCancel(context.Background())
	t.Cleanup(cancel)
	var output bytes.Buffer
	options.Logger = log.New(&output, "", 0)
	done := make(chan error, 1)
	go func() { done <- Run(ctx, options, func() *exec.Cmd { return helper(mode, logPath) }) }()
	return cancel, done, &output
}

func waitDone(t *testing.T, done chan error) {
	t.Helper()
	select {
	case err := <-done:
		if err != nil {
			t.Fatal(err)
		}
	case <-time.After(10 * time.Second):
		t.Fatal("the supervisor did not stop")
	}
}

func TestCrashStartsServerAgainWithLongerPauses(t *testing.T) {
	logPath := filepath.Join(t.TempDir(), "log")
	cancel, done, output := run(t, Options{MinDelay: 10 * time.Millisecond, MaxDelay: 40 * time.Millisecond}, "crash", logPath)
	waitFor(t, logPath, "start", 5)
	cancel()
	waitDone(t, done)
	for _, pause := range []string{"in 10ms", "in 20ms", "in 40ms"} {
		if !strings.Contains(output.String(), pause) {
			t.Errorf("no pause %q in %s", pause, output)
		}
	}
	if strings.Contains(output.String(), "in 80ms") {
		t.Errorf("the pause is above the limit: %s", output)
	}
}

func TestStableRunResetsPause(t *testing.T) {
	logPath := filepath.Join(t.TempDir(), "log")
	cancel, done, output := run(t, Options{MinDelay: 10 * time.Millisecond, StableAfter: time.Nanosecond}, "crash", logPath)
	waitFor(t, logPath, "start", 4)
	cancel()
	waitDone(t, done)
	if strings.Contains(output.String(), "in 40ms") {
		t.Fatalf("the pause increased after a stable run: %s", output)
	}
}

func TestStopIsForwardedToServer(t *testing.T) {
	logPath := filepath.Join(t.TempDir(), "log")
	cancel, done, _ := run(t, Options{}, "serve", logPath)
	waitFor(t, logPath, "start", 1)
	cancel()
	waitDone(t, done)
	waitFor(t, logPath, "stop", 1)
}

func TestStopOfHungServerHasLimit(t *testing.T) {
	logPath := filepath.Join(t.TempDir(), "log")
	cancel, done, _ := run(t, Options{StopTimeout: 50 * time.Millisecond}, "ignore", logPath)
	waitFor(t, logPath, "start", 1)
	cancel()
	waitDone(t, done)
}

func TestMissingProgramIsNotFatal(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 100*time.Millisecond)
	defer cancel()
	starts := 0
	err := Run(ctx, Options{MinDelay: time.Millisecond, Logger: log.New(&bytes.Buffer{}, "", 0)}, func() *exec.Cmd {
		starts++
		return exec.Command(filepath.Join(t.TempDir(), "missing"))
	})
	if err != nil || starts < 2 {
		t.Fatalf("err = %v starts = %d", err, starts)
	}
}

func TestWantedOnlyInFirstProcess(t *testing.T) {
	t.Setenv("ARDOR_MANAGERD_SUPERVISE", "off")
	if Wanted() {
		t.Error("the supervision was not disabled")
	}
	t.Setenv("ARDOR_MANAGERD_SUPERVISE", "")
	t.Setenv(childVariable, "1")
	if Wanted() {
		t.Error("the server supervises another server")
	}
	// The server starts the updater, and the updater starts the new manager. An
	// inherited mark would disable the supervision of that manager.
	if value, set := os.LookupEnv(childVariable); set {
		t.Errorf("child processes inherit the mark %q", value)
	}
}
