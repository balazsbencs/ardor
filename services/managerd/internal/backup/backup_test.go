package backup

import (
	"archive/zip"
	"bytes"
	"os"
	"path/filepath"
	"testing"
	"time"
)

func TestRoundTripReplacesAssetsAndPresets(t *testing.T) {
	source := t.TempDir()
	write(t, source, "models/clean.nam", "model")
	write(t, source, "irs/cab.wav", "cab")
	write(t, source, "reverb-irs/hall.wav", "hall")
	scenePreset := `{"version":4,"name":"Scenes","routing":"serial","global":{"inputGainDb":0,"outputGainDb":0,"safetyLimitDb":-1},"blocks":[],"sceneSet":{"defaultSceneId":"scene-1","openIn":"scenes","scenes":[{"id":"scene-1","name":"One","enterTimeMs":0,"outputTrimDb":0,"targets":[]},{"id":"scene-2","name":"Two","enterTimeMs":500,"outputTrimDb":1,"targets":[]},{"id":"scene-3","name":"Three","enterTimeMs":0,"outputTrimDb":0,"targets":[]},{"id":"scene-4","name":"Four","enterTimeMs":0,"outputTrimDb":0,"targets":[]}]},"sceneMidiMappings":[{"channel":0,"controlChange":70,"action":"selectScene","sceneId":"scene-2"}]}`
	write(t, source, "presets/bank-002/preset-3.json", scenePreset)
	var archive bytes.Buffer
	manifest, err := Export(source, &archive, time.Unix(100, 0))
	if err != nil {
		t.Fatal(err)
	}
	if manifest.FileCount != 4 {
		t.Fatalf("file count=%d", manifest.FileCount)
	}

	target := t.TempDir()
	write(t, target, "models/old.nam", "old")
	reader := bytes.NewReader(archive.Bytes())
	result, err := Import(target, reader, reader.Size())
	if err != nil {
		t.Fatal(err)
	}
	if result.AssetCount != 3 || result.PresetCount != 1 {
		t.Fatalf("result=%+v", result)
	}
	if _, err := os.Stat(filepath.Join(target, "models", "old.nam")); !os.IsNotExist(err) {
		t.Fatalf("old asset still exists: %v", err)
	}
	if body, err := os.ReadFile(filepath.Join(target, "models", "clean.nam")); err != nil || string(body) != "model" {
		t.Fatalf("restored asset=%q err=%v", body, err)
	}
	if body, err := os.ReadFile(filepath.Join(target, "presets/bank-002/preset-3.json")); err != nil || string(body) != scenePreset {
		t.Fatalf("restored scene preset changed: %q err=%v", body, err)
	}
}

func TestInvalidArchiveDoesNotChangeCurrentData(t *testing.T) {
	target := t.TempDir()
	write(t, target, "models/current.nam", "keep")
	var archive bytes.Buffer
	zw := zip.NewWriter(&archive)
	w, _ := zw.Create("../escape.nam")
	_, _ = w.Write([]byte("bad"))
	_ = zw.Close()
	reader := bytes.NewReader(archive.Bytes())
	if _, err := Import(target, reader, reader.Size()); err == nil {
		t.Fatal("unsafe archive was accepted")
	}
	if body, err := os.ReadFile(filepath.Join(target, "models", "current.nam")); err != nil || string(body) != "keep" {
		t.Fatalf("current data changed: %q err=%v", body, err)
	}
}

func write(t *testing.T, root, name, body string) {
	t.Helper()
	filename := filepath.Join(root, filepath.FromSlash(name))
	if err := os.MkdirAll(filepath.Dir(filename), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filename, []byte(body), 0o644); err != nil {
		t.Fatal(err)
	}
}

func TestRoundTripNestedModelsAndLibrary(t *testing.T) {
	source := t.TempDir()
	model := "models/Pack #1/Snapshots/lead.NAM"
	metadata := `{"version":1,"revision":3,"names":{"Pack #1/Snapshots/lead.NAM":"Lead"},"favorites":["Pack #1/Snapshots/lead.NAM"]}`
	write(t, source, model, "model")
	write(t, source, "models/.ardor-library.json", metadata)
	write(t, source, "models/Pack #1/._lead.NAM", "ignored")
	var archive bytes.Buffer
	manifest, err := Export(source, &archive, time.Unix(100, 0))
	if err != nil || manifest.FileCount != 2 {
		t.Fatalf("export = %+v, %v", manifest, err)
	}
	target := t.TempDir()
	reader := bytes.NewReader(archive.Bytes())
	if _, err := Import(target, reader, reader.Size()); err != nil {
		t.Fatal(err)
	}
	for name, want := range map[string]string{model: "model", "models/.ardor-library.json": metadata} {
		got, err := os.ReadFile(filepath.Join(target, name))
		if err != nil || string(got) != want {
			t.Fatalf("restored %s = %q, %v", name, got, err)
		}
	}
}

func TestRestoreLegacyHiddenFlatModel(t *testing.T) {
	var archive bytes.Buffer
	zw := zip.NewWriter(&archive)
	for name, body := range map[string]string{
		"manifest.json":    `{"format":"ardor-backup","version":1,"fileCount":1}`,
		"models/.lead.nam": "legacy capture",
	} {
		entry, err := zw.Create(name)
		if err != nil {
			t.Fatal(err)
		}
		if _, err := entry.Write([]byte(body)); err != nil {
			t.Fatal(err)
		}
	}
	if err := zw.Close(); err != nil {
		t.Fatal(err)
	}
	target := t.TempDir()
	reader := bytes.NewReader(archive.Bytes())
	if _, err := Import(target, reader, reader.Size()); err != nil {
		t.Fatal(err)
	}
	got, err := os.ReadFile(filepath.Join(target, "models", ".lead.nam"))
	if err != nil || string(got) != "legacy capture" {
		t.Fatalf("restored legacy capture = %q, %v", got, err)
	}
	var exported bytes.Buffer
	manifest, err := Export(target, &exported, time.Now())
	if err != nil || manifest.FileCount != 0 {
		t.Fatalf("export should exclude hidden models: %+v, %v", manifest, err)
	}
}
