package eventlog

import (
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
)

// TestMain also is the program that writes to the log and then crashes.
func TestMain(m *testing.M) {
	path := os.Getenv("EVENTLOG_TEST_PATH")
	if path == "" {
		os.Exit(m.Run())
	}
	if active, err := Start(path); err != nil || !active {
		os.Exit(9)
	}
	panic("lost message")
}

func TestCrashMessageStaysInTheLog(t *testing.T) {
	if runtime.GOOS != "linux" {
		t.Skip("the event log is only available on Linux")
	}
	path := filepath.Join(t.TempDir(), "logs", "managerd.log")
	command := exec.Command(os.Args[0])
	command.Env = append(os.Environ(), "EVENTLOG_TEST_PATH="+path)
	if err := command.Run(); err == nil || command.ProcessState.ExitCode() == 9 {
		t.Fatalf("the program did not crash with a log: %v", err)
	}
	body, err := os.ReadFile(path)
	if err != nil || !strings.Contains(string(body), "panic: lost message") || !strings.Contains(string(body), "goroutine") {
		t.Fatalf("err=%v log=%q", err, body)
	}
}

func TestVisibleOutputStays(t *testing.T) {
	file, err := os.Create(filepath.Join(t.TempDir(), "terminal"))
	if err != nil {
		t.Fatal(err)
	}
	defer file.Close()
	if Discarded(file) {
		t.Fatal("a file is not /dev/null")
	}
	null, err := os.OpenFile(os.DevNull, os.O_WRONLY, 0)
	if err != nil {
		t.Fatal(err)
	}
	defer null.Close()
	if !Discarded(null) {
		t.Fatal("/dev/null was not found")
	}
}

func TestFullLogMovesAway(t *testing.T) {
	path := filepath.Join(t.TempDir(), "log")
	writer, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_APPEND, 0o600)
	if err != nil {
		t.Fatal(err)
	}
	defer writer.Close()
	write := func(text string) {
		t.Helper()
		if _, err := writer.WriteString(text); err != nil {
			t.Fatal(err)
		}
	}
	write("small\n")
	if err := rotate(path, 100); err != nil {
		t.Fatal(err)
	}
	write(strings.Repeat("x", 300) + "last\n")
	if err := rotate(path, 100); err != nil {
		t.Fatal(err)
	}
	write("new\n")
	old, _ := os.ReadFile(path + ".1")
	current, _ := os.ReadFile(path)
	if len(old) != 100 || !strings.HasSuffix(string(old), "last\n") || string(current) != "new\n" {
		t.Fatalf("old=%q current=%q", old, current)
	}
}
