package runtimecontrol

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
)

func TestQueueCommandsAtomically(t *testing.T) {
	root := t.TempDir()
	if err := QueueAssetReload(root); err != nil {
		t.Fatal(err)
	}
	if err := QueueApplyPreset(root, 2, 3); err != nil {
		t.Fatal(err)
	}

	directory := filepath.Join(root, "runtime", "commands")
	entries, err := os.ReadDir(directory)
	if err != nil {
		t.Fatal(err)
	}
	if len(entries) != 2 {
		t.Fatalf("commands=%d", len(entries))
	}

	commands := make(map[string]Command)
	for _, entry := range entries {
		if filepath.Ext(entry.Name()) != ".json" {
			t.Fatalf("unexpected command file %q", entry.Name())
		}
		body, err := os.ReadFile(filepath.Join(directory, entry.Name()))
		if err != nil {
			t.Fatal(err)
		}
		var command Command
		if err := json.Unmarshal(body, &command); err != nil {
			t.Fatal(err)
		}
		commands[command.Type] = command
	}
	if commands[TypeReloadAssets].Type != TypeReloadAssets {
		t.Fatalf("reload command=%+v", commands[TypeReloadAssets])
	}
	if apply := commands[TypeApplyPreset]; apply.Bank != 2 || apply.Slot != 3 {
		t.Fatalf("apply command=%+v", apply)
	}
	if commands[TypeApplyPreset].ID == "" {
		t.Fatal("apply command has no correlation id")
	}
	status, err := ReadApplyStatus(root, commands[TypeApplyPreset].ID)
	if err != nil {
		t.Fatal(err)
	}
	if status.State != "pending" || status.Bank != 2 || status.Slot != 3 {
		t.Fatalf("pending status=%+v", status)
	}
}

func TestReadApplyStatusRejectsUnsafeIDs(t *testing.T) {
	if _, err := ReadApplyStatus(t.TempDir(), "../active-preset"); !os.IsNotExist(err) {
		t.Fatalf("unsafe id error=%v", err)
	}
}

func TestApplyCommandsRetainZeroBankAndSlot(t *testing.T) {
	for _, selection := range [][2]int{{0, 0}, {0, 3}, {98, 0}} {
		root := t.TempDir()
		if _, err := QueueApplyPresetWithID(root, selection[0], selection[1]); err != nil {
			t.Fatal(err)
		}
		directory := filepath.Join(root, "runtime", "commands")
		body, err := os.ReadFile(filepath.Join(directory, mustOnlyEntry(t, directory)))
		if err != nil {
			t.Fatal(err)
		}
		// The C++ consumer defaults missing fields to -1 and rejects them.
		// Decoding into Command alone would conceal missing zero-valued fields.
		var payload map[string]any
		if err := json.Unmarshal(body, &payload); err != nil {
			t.Fatal(err)
		}
		for index, key := range []string{"bank", "slot"} {
			value, present := payload[key]
			if !present || value != float64(selection[index]) {
				t.Fatalf("selection %v: missing or incorrect %s in %s", selection, key, body)
			}
		}
	}
}

func TestQueueSceneRecallUsesEphemeralCommandChannel(t *testing.T) {
	root := t.TempDir()
	if err := QueueSceneRecall(root, 42, "scene-solo", "request-1"); err != nil {
		t.Fatal(err)
	}
	body, err := os.ReadFile(filepath.Join(root, "runtime", "live-commands", mustOnlyEntry(t, filepath.Join(root, "runtime", "live-commands"))))
	if err != nil {
		t.Fatal(err)
	}
	var command Command
	if err := json.Unmarshal(body, &command); err != nil {
		t.Fatal(err)
	}
	if command.Type != TypeRecallScene || command.Generation != 42 || command.SceneID != "scene-solo" || command.RequestID != "request-1" {
		t.Fatalf("scene command=%+v", command)
	}
	if _, err := os.Stat(filepath.Join(root, "runtime", "commands")); !os.IsNotExist(err) {
		t.Fatal("scene recall leaked into durable command queue")
	}
}

func TestStoreUsesExplicitRuntimeDirOutsideDataRoot(t *testing.T) {
	dataRoot := t.TempDir()
	runtimeDir := t.TempDir()
	store := NewStore(ResolveDir(dataRoot, runtimeDir))
	id, err := store.QueueApplyPresetWithID(1, 2)
	if err != nil {
		t.Fatal(err)
	}
	status, err := store.ReadApplyStatus(id)
	if err != nil || status.State != "pending" || status.Bank != 1 || status.Slot != 2 {
		t.Fatalf("status=%+v err=%v", status, err)
	}
	if err := store.QueueSceneRecall(7, "lead", "req-1"); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(dataRoot, "runtime")); !os.IsNotExist(err) {
		t.Fatal("explicit runtimeDir unexpectedly wrote under dataRoot/runtime")
	}
}

func mustOnlyEntry(t *testing.T, directory string) string {
	t.Helper()
	entries, err := os.ReadDir(directory)
	if err != nil || len(entries) != 1 {
		t.Fatalf("entries=%v error=%v", entries, err)
	}
	return entries[0].Name()
}
