package backup

import (
	"archive/zip"
	"bytes"
	"os"
	"path/filepath"
	"testing"
	"time"
)

func exportFixture(t *testing.T) *bytes.Reader {
	t.Helper()
	source := t.TempDir()
	write(t, source, "models/new.nam", "new")
	var archive bytes.Buffer
	if _, err := Export(source, &archive, time.Unix(100, 0)); err != nil {
		t.Fatal(err)
	}
	return bytes.NewReader(archive.Bytes())
}

// The pedal mounts its root filesystem read-only and its data root on a
// separate partition, so a restore must not write beside the data root.
func TestImportWorksWhenDataRootParentIsReadOnly(t *testing.T) {
	parent := t.TempDir()
	root := filepath.Join(parent, "data")
	write(t, root, "models/old.nam", "old")
	if err := os.Chmod(parent, 0o555); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = os.Chmod(parent, 0o755) })
	if probe, err := os.CreateTemp(parent, "probe"); err == nil {
		_ = probe.Close()
		_ = os.Remove(probe.Name())
		t.Skip("this user can write to a read-only directory")
	}

	archive := exportFixture(t)
	if _, err := Import(root, archive, archive.Size()); err != nil {
		t.Fatalf("restore with a read-only parent: %v", err)
	}
	if body, err := os.ReadFile(filepath.Join(root, "models/new.nam")); err != nil || string(body) != "new" {
		t.Fatalf("restored model=%q err=%v", body, err)
	}
	assertNoWorkDirectories(t, root)
}

func TestImportFailureLeavesNoWorkDirectories(t *testing.T) {
	root := t.TempDir()
	write(t, root, "models/old.nam", "old")
	var archive bytes.Buffer
	zw := zip.NewWriter(&archive)
	if err := zw.Close(); err != nil {
		t.Fatal(err)
	}
	reader := bytes.NewReader(archive.Bytes())
	if _, err := Import(root, reader, reader.Size()); err == nil {
		t.Fatal("a backup with no manifest was accepted")
	}
	assertNoWorkDirectories(t, root)
}

func TestRecoverPutsBackDataAfterInterruptedRestore(t *testing.T) {
	root := t.TempDir()
	write(t, root, rollbackName+"/models/old.nam", "old")
	write(t, root, "models/half.nam", "half")
	write(t, root, "presets/bank-000/preset-0.json", "{}")
	write(t, root, stagePrefix+"123/irs/cab.wav", "cab")

	if err := Recover(root); err != nil {
		t.Fatal(err)
	}
	if body, err := os.ReadFile(filepath.Join(root, "models/old.nam")); err != nil || string(body) != "old" {
		t.Fatalf("old model=%q err=%v", body, err)
	}
	if _, err := os.Stat(filepath.Join(root, "models/half.nam")); !os.IsNotExist(err) {
		t.Fatalf("part of the interrupted restore is still present: %v", err)
	}
	if _, err := os.Stat(filepath.Join(root, "presets/bank-000/preset-0.json")); err != nil {
		t.Fatalf("a directory that did not move was changed: %v", err)
	}
	assertNoWorkDirectories(t, root)
}

func TestRecoverKeepsCompletedRestore(t *testing.T) {
	root := t.TempDir()
	write(t, root, completedName+"/models/old.nam", "old")
	write(t, root, "models/new.nam", "new")
	if err := Recover(root); err != nil {
		t.Fatal(err)
	}
	if body, err := os.ReadFile(filepath.Join(root, "models/new.nam")); err != nil || string(body) != "new" {
		t.Fatalf("new model=%q err=%v", body, err)
	}
	assertNoWorkDirectories(t, root)
}

func TestRecoverWithNothingToDo(t *testing.T) {
	root := t.TempDir()
	write(t, root, "models/current.nam", "keep")
	if err := Recover(root); err != nil {
		t.Fatal(err)
	}
	if err := Recover(filepath.Join(root, "missing")); err != nil {
		t.Fatalf("a missing data root is not an error: %v", err)
	}
}

// A failure after the first install must also remove data for a directory that
// did not exist before the restore.
func TestFailedSwapRemovesNewlyInstalledDirectories(t *testing.T) {
	root := t.TempDir()
	write(t, root, "models/old.nam", "old")
	stage := filepath.Join(root, stagePrefix+"test")
	last := dataDirs[len(dataDirs)-1]
	for _, dir := range dataDirs {
		if dir != last { // the last install fails because its source is missing
			write(t, stage, dir+"/new.bin", "new")
		}
	}
	if err := replaceDirs(root, stage); err == nil {
		t.Fatal("a swap with a missing stage directory succeeded")
	}
	if body, err := os.ReadFile(filepath.Join(root, "models/old.nam")); err != nil || string(body) != "old" {
		t.Fatalf("old model=%q err=%v", body, err)
	}
	for _, dir := range dataDirs {
		if _, err := os.Stat(filepath.Join(root, dir, "new.bin")); !os.IsNotExist(err) {
			t.Errorf("%s keeps data from the failed restore: %v", dir, err)
		}
	}
}

func assertNoWorkDirectories(t *testing.T, root string) {
	t.Helper()
	entries, err := os.ReadDir(root)
	if err != nil {
		t.Fatal(err)
	}
	for _, entry := range entries {
		if entry.Name()[0] == '.' {
			t.Errorf("work directory %s is still present", entry.Name())
		}
	}
}

func TestCleanupFailureDoesNotUndoCommit(t *testing.T) {
	root := t.TempDir()
	write(t, root, "models/pack/old.nam", "old")
	if err := os.Chmod(filepath.Join(root, "models/pack"), 0555); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() {
		for _, prefix := range []string{"", completedName} {
			_ = os.Chmod(filepath.Join(root, prefix, "models/pack"), 0755)
		}
	})
	archive := exportFixture(t)
	if _, err := Import(root, archive, archive.Size()); err != nil {
		t.Fatal(err)
	}
	if err := os.Chmod(filepath.Join(root, completedName, "models/pack"), 0755); err != nil && !os.IsNotExist(err) {
		t.Fatal(err)
	}
	if err := Recover(root); err != nil {
		t.Fatal(err)
	}
	if body, err := os.ReadFile(filepath.Join(root, "models/new.nam")); err != nil || string(body) != "new" {
		t.Fatal("committed model missing")
	}
	assertNoWorkDirectories(t, root)
}
