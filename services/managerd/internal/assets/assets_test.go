package assets

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestSanitizeFilename(t *testing.T) {
	got, err := SanitizeFilename("../../Clean Amp!.nam", KindModel)
	if err != nil {
		t.Fatal(err)
	}
	if got != "Clean_Amp_.nam" {
		t.Fatalf("got %q", got)
	}

	got, err = SanitizeFilename("Room 1.WAV", KindIR)
	if err != nil {
		t.Fatal(err)
	}
	if got != "Room_1.wav" {
		t.Fatalf("got %q", got)
	}

	if _, err := SanitizeFilename("cab.wav", KindModel); err == nil {
		t.Fatal("expected wrong extension to fail")
	}
}

func TestStoreSaveListDelete(t *testing.T) {
	root := t.TempDir()
	store := NewStore(root)

	info, err := store.Save(KindModel, "Clean Amp!.nam", strings.NewReader("nam-bytes"), false)
	if err != nil {
		t.Fatal(err)
	}
	if info.ID != "Clean_Amp_.nam" || info.Path != "models/Clean_Amp_.nam" || info.Kind != "model" {
		t.Fatalf("bad info: %+v", info)
	}
	if _, err := os.Stat(filepath.Join(root, "models", "Clean_Amp_.nam")); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(root, "models", "Clean_Amp_.nam.tmp")); !os.IsNotExist(err) {
		t.Fatalf("tmp file should be gone, err=%v", err)
	}

	if _, err := store.Save(KindModel, "Clean Amp!.nam", strings.NewReader("new"), false); err == nil {
		t.Fatal("duplicate without overwrite should fail")
	}
	if _, err := store.Save(KindModel, "Clean Amp!.nam", strings.NewReader("new"), true); err != nil {
		t.Fatal(err)
	}

	if _, err := store.Save(KindIR, "Open Back.wav", strings.NewReader("wav"), false); err != nil {
		t.Fatal(err)
	}
	models, err := store.List(KindModel)
	if err != nil {
		t.Fatal(err)
	}
	if len(models) != 1 {
		t.Fatalf("models len=%d", len(models))
	}
	irs, err := store.List(KindIR)
	if err != nil {
		t.Fatal(err)
	}
	if len(irs) != 1 || irs[0].Path != "irs/Open_Back.wav" {
		t.Fatalf("bad irs: %+v", irs)
	}
	if _, err := store.Save(KindReverbIR, "Small Room.wav", strings.NewReader("wav"), false); err != nil {
		t.Fatal(err)
	}
	reverbIrs, err := store.List(KindReverbIR)
	if err != nil {
		t.Fatal(err)
	}
	if len(reverbIrs) != 1 || reverbIrs[0].Path != "reverb-irs/Small_Room.wav" {
		t.Fatalf("bad reverb irs: %+v", reverbIrs)
	}

	if err := store.Delete(KindModel, "Clean_Amp_.nam"); err != nil {
		t.Fatal(err)
	}
	models, err = store.List(KindModel)
	if err != nil {
		t.Fatal(err)
	}
	if len(models) != 0 {
		t.Fatalf("models len after delete=%d", len(models))
	}
}

func TestStoreRename(t *testing.T) {
	root := t.TempDir()
	store := NewStore(root)
	if _, err := store.Save(KindModel, "Raw Capture.nam", strings.NewReader("nam"), false); err != nil {
		t.Fatal(err)
	}
	renamed, err := store.Rename(KindModel, "Raw_Capture.nam", "01 - Clean Amp.nam")
	if err != nil {
		t.Fatal(err)
	}
	if renamed.Filename != "01_-_Clean_Amp.nam" || renamed.Path != "models/01_-_Clean_Amp.nam" {
		t.Fatalf("bad renamed info: %+v", renamed)
	}
	if _, err := os.Stat(filepath.Join(root, "models", "Raw_Capture.nam")); !os.IsNotExist(err) {
		t.Fatalf("old asset remains, err=%v", err)
	}
	if _, err := store.Rename(KindModel, "01_-_Clean_Amp.nam", "wrong.wav"); err == nil {
		t.Fatal("expected mismatched extension to fail")
	}
}

func TestRenameRejectsInvalidComponents(t *testing.T) {
	root := t.TempDir()
	store := NewStore(root)
	if _, err := store.Save(KindModel, "Original.nam", strings.NewReader("original"), false); err != nil {
		t.Fatal(err)
	}
	for _, id := range []string{"../Original.nam", `..\Original.nam`, "/Original.nam", `folder\Original.nam`, "folder/Original.nam"} {
		if _, err := store.Rename(KindModel, id, "Renamed.nam"); err == nil {
			t.Fatalf("accepted invalid id %q", id)
		}
	}
	if _, err := store.Rename(KindModel, "Original.nam", "Cannot..Manage.nam"); err == nil {
		t.Fatal("accepted filename that cannot later be addressed by Rename/Delete")
	}
	bytes, err := os.ReadFile(filepath.Join(root, "models", "Original.nam"))
	if err != nil || string(bytes) != "original" {
		t.Fatalf("invalid requests changed original asset: %q, %v", bytes, err)
	}
	// Client-side paths are sanitized before the stored component is checked.
	info, err := store.Rename(KindModel, "Original.nam", `folder\Valid Name.nam`)
	if err != nil || info.Filename != "Valid_Name.nam" {
		t.Fatalf("valid sanitized rename: %+v, %v", info, err)
	}
}

func TestListNestedModels(t *testing.T) {
	root := t.TempDir()
	for _, name := range []string{"same.nam", "Pack #1/same.nam", "Pack #1/live.NAM", "Pack #1/._same.nam", ".hidden/other.nam"} {
		file := filepath.Join(root, "models", name)
		if err := os.MkdirAll(filepath.Dir(file), 0755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(file, []byte("{}"), 0644); err != nil {
			t.Fatal(err)
		}
	}
	got, err := NewStore(root).List(KindModel)
	if err != nil {
		t.Fatal(err)
	}
	want := []string{"Pack #1/live.NAM", "Pack #1/same.nam", "same.nam"}
	if len(got) != len(want) {
		t.Fatalf("got %d models, want %d", len(got), len(want))
	}
	for i, id := range want {
		if got[i].ID != id || got[i].Path != "models/"+id || got[i].Filename != filepath.Base(id) {
			t.Errorf("model %d = %+v, want %q", i, got[i], id)
		}
	}
}

func TestNestedModelUploadAndLibrary(t *testing.T) {
	store := NewStore(t.TempDir())
	first, second := "Pack #1/α.nam", "Pack #1/β.nam"
	favorite := true
	for _, id := range []string{first, second} {
		info, err := store.Save(KindModel, id, strings.NewReader("{}"), false)
		if err != nil || info.Path != "models/"+id {
			t.Fatalf("save %q = %+v, %v", id, info, err)
		}
		if err := store.EditModel(KindModel, id, ModelEdit{Favorite: &favorite}); err != nil {
			t.Fatal(err)
		}
	}
	displayName := "Clean"
	if err := store.EditModel(KindModel, second, ModelEdit{DisplayName: &displayName, Move: -1}); err != nil {
		t.Fatal(err)
	}
	files, err := store.List(KindModel)
	if err != nil || len(files) != 2 || files[0].FavoriteRank != 2 || files[1].FavoriteRank != 1 || files[1].DisplayName != displayName {
		t.Fatalf("list after edit = %+v, %v", files, err)
	}
	if _, err := store.Save(KindModel, first, strings.NewReader("{}"), false); err != ErrExists {
		t.Fatalf("duplicate upload = %v", err)
	}
	if _, err := store.Save(KindModel, "Pack #1/../other.nam", strings.NewReader("{}"), false); err == nil {
		t.Fatal("expected invalid path to be rejected")
	}
	if err := store.Delete(KindModel, first); err != nil {
		t.Fatal(err)
	}
}

func TestReplaceExactFlatModelPath(t *testing.T) {
	root := t.TempDir()
	models := filepath.Join(root, "models")
	if err := os.Mkdir(models, 0755); err != nil {
		t.Fatal(err)
	}
	for name, content := range map[string]string{"Drive One.NAM": "selected", "Drive_One.nam": "other"} {
		if err := os.WriteFile(filepath.Join(models, name), []byte(content), 0644); err != nil {
			t.Fatal(err)
		}
	}
	store := NewStore(root)
	info, err := store.SaveModelPath("Drive One.NAM", strings.NewReader("replacement"), true)
	if err != nil || info.ID != "Drive One.NAM" {
		t.Fatalf("replacement = %+v, %v", info, err)
	}
	for name, want := range map[string]string{"Drive One.NAM": "replacement", "Drive_One.nam": "other"} {
		got, err := os.ReadFile(filepath.Join(models, name))
		if err != nil || string(got) != want {
			t.Fatalf("%s = %q, %v", name, got, err)
		}
	}
}
