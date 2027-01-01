package backup

import (
	"archive/zip"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"io/fs"
	"log"
	"os"
	"path"
	"path/filepath"
	"regexp"
	"slices"
	"strings"
	"sync"
	"time"

	"ardor.local/managerd/internal/assets"
	"ardor.local/managerd/internal/presets"
)

const FormatVersion = 1

// Restore work directories live inside the data root. On the pedal, only the
// data partition is writable, and a rename cannot cross to another filesystem.
const (
	stagePrefix   = ".restore-stage-"
	rollbackName  = ".restore-rollback"
	completedName = ".restore-completed"
)

var presetPath = regexp.MustCompile(`^presets/bank-\d{3}/preset-[0-3]\.json$`)

type Manifest struct {
	Format    string    `json:"format"`
	Version   int       `json:"version"`
	CreatedAt time.Time `json:"createdAt"`
	FileCount int       `json:"fileCount"`
}

type Result struct {
	AssetCount  int `json:"assetCount"`
	PresetCount int `json:"presetCount"`
}

var dataDirs = []string{"models", "irs", "reverb-irs", "presets"}

func Export(root string, dst io.Writer, now time.Time) (Manifest, error) {
	manifest := Manifest{Format: "ardor-backup", Version: FormatVersion, CreatedAt: now.UTC()}
	zw := zip.NewWriter(dst)
	for _, dir := range dataDirs {
		base := filepath.Join(root, dir)
		err := filepath.WalkDir(base, func(filename string, entry os.DirEntry, err error) error {
			if errors.Is(err, os.ErrNotExist) {
				return nil
			}
			if err != nil {
				return err
			}
			if entry.IsDir() {
				return nil
			}
			if !entry.Type().IsRegular() {
				return nil
			}
			rel, err := filepath.Rel(root, filename)
			if err != nil {
				return err
			}
			name := filepath.ToSlash(rel)
			if !validDataPath(name) {
				return nil
			}
			in, err := os.Open(filename)
			if err != nil {
				return err
			}
			info, err := entry.Info()
			if err != nil {
				in.Close()
				return err
			}
			header, err := zip.FileInfoHeader(info)
			if err != nil {
				in.Close()
				return err
			}
			header.Name, header.Method = name, zip.Deflate
			out, err := zw.CreateHeader(header)
			if err == nil {
				_, err = io.Copy(out, in)
			}
			closeErr := in.Close()
			if err != nil {
				return err
			}
			if closeErr != nil {
				return closeErr
			}
			manifest.FileCount++
			return nil
		})
		if err != nil && !errors.Is(err, os.ErrNotExist) {
			return Manifest{}, err
		}
	}
	body, _ := json.MarshalIndent(manifest, "", "  ")
	w, err := zw.Create("manifest.json")
	if err != nil {
		return Manifest{}, err
	}
	if _, err = w.Write(append(body, '\n')); err != nil {
		return Manifest{}, err
	}
	if err = zw.Close(); err != nil {
		return Manifest{}, err
	}
	return manifest, nil
}

// importMutex permits one restore at a time. Restores share the rollback
// directory in the data root.
var importMutex sync.Mutex

func Import(root string, archive io.ReaderAt, size int64) (Result, error) {
	importMutex.Lock()
	defer importMutex.Unlock()
	zr, err := zip.NewReader(archive, size)
	if err != nil {
		return Result{}, fmt.Errorf("open backup: %w", err)
	}
	if err := os.MkdirAll(root, 0o755); err != nil {
		return Result{}, err
	}
	stage, err := os.MkdirTemp(root, stagePrefix)
	if err != nil {
		return Result{}, err
	}
	defer os.RemoveAll(stage)
	var manifest Manifest
	result := Result{}
	foundManifest := false
	var expanded uint64
	for _, file := range zr.File {
		name := path.Clean(file.Name)
		if name != file.Name || strings.HasPrefix(name, "/") || strings.HasPrefix(name, "../") {
			return Result{}, fmt.Errorf("unsafe backup path %q", file.Name)
		}
		if file.FileInfo().IsDir() {
			continue
		}
		expanded += file.UncompressedSize64
		if expanded > 8<<30 {
			return Result{}, errors.New("backup expands beyond 8 GiB limit")
		}
		if name == "manifest.json" {
			if foundManifest {
				return Result{}, errors.New("backup contains more than one manifest")
			}
			foundManifest = true
			r, err := file.Open()
			if err != nil {
				return Result{}, err
			}
			err = json.NewDecoder(io.LimitReader(r, 64<<10)).Decode(&manifest)
			r.Close()
			if err != nil {
				return Result{}, fmt.Errorf("read manifest: %w", err)
			}
			continue
		}
		legacyFlatModel := path.Dir(name) == "models" && strings.EqualFold(path.Ext(name), ".nam")
		if !validDataPath(name) && !legacyFlatModel {
			return Result{}, fmt.Errorf("unsupported backup file %q", name)
		}
		target := filepath.Join(stage, filepath.FromSlash(name))
		if err := os.MkdirAll(filepath.Dir(target), 0o755); err != nil {
			return Result{}, err
		}
		r, err := file.Open()
		if err != nil {
			return Result{}, err
		}
		out, err := os.OpenFile(target, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0o644)
		if err == nil {
			_, err = io.Copy(out, r)
			if err == nil {
				err = out.Sync()
			}
		}
		if out != nil {
			if closeErr := out.Close(); err == nil {
				err = closeErr
			}
		}
		r.Close()
		if err != nil {
			return Result{}, fmt.Errorf("extract %s: %w", name, err)
		}
		if strings.HasPrefix(name, "presets/") {
			var preset presets.Preset
			body, err := os.ReadFile(target)
			if err != nil {
				return Result{}, err
			}
			if err = json.Unmarshal(body, &preset); err != nil {
				return Result{}, fmt.Errorf("invalid preset %s: %w", name, err)
			}
			if err = presets.Validate(preset); err != nil {
				return Result{}, fmt.Errorf("invalid preset %s: %w", name, err)
			}
			result.PresetCount++
		} else {
			result.AssetCount++
		}
	}
	if !foundManifest || manifest.Format != "ardor-backup" || manifest.Version != FormatVersion {
		return Result{}, errors.New("file is not a supported Ardor backup")
	}
	if manifest.FileCount != result.AssetCount+result.PresetCount {
		return Result{}, errors.New("backup manifest file count does not match archive")
	}
	for _, dir := range dataDirs {
		if err := os.MkdirAll(filepath.Join(stage, dir), 0o755); err != nil {
			return Result{}, err
		}
	}
	if err := assets.ValidateModelLibrary(filepath.Join(stage, "models")); err != nil {
		return Result{}, err
	}
	// The files are durable now, but not their names in the new directories.
	if err := syncTree(stage); err != nil {
		return Result{}, err
	}
	if err := replaceDirs(root, stage); err != nil {
		return Result{}, err
	}
	return result, nil
}

func replaceDirs(root, stage string) error {
	// A rollback directory from an interrupted restore holds the only copy of
	// the previous data. Put it back before this restore starts.
	if err := Recover(root, filepath.Base(stage)); err != nil {
		return err
	}
	rollback := filepath.Join(root, rollbackName)
	if err := os.Mkdir(rollback, 0o755); err != nil {
		return err
	}
	if err := swapDirs(root, stage, rollback); err != nil {
		return errors.Join(err, Recover(root, filepath.Base(stage)))
	}
	// This rename is the commit point. Until it is durable, Recover returns to
	// the previous data.
	completed := filepath.Join(root, completedName)
	if err := os.Rename(rollback, completed); err != nil {
		return errors.Join(err, Recover(root, filepath.Base(stage)))
	}
	if err := syncDirectory(root); err != nil {
		return err
	}
	// The durable commit already succeeded. Recover retries cleanup at startup.
	if err := os.RemoveAll(completed); err != nil {
		log.Printf("clean up committed restore: %q", err)
	}
	return nil
}

func swapDirs(root, stage, rollback string) error {
	for _, dir := range dataDirs {
		current := filepath.Join(root, dir)
		// Each directory needs a rollback entry, also when it did not exist.
		// Recover uses that entry to remove the new data after a failure.
		if err := os.MkdirAll(current, 0o755); err != nil {
			return err
		}
		if err := os.Rename(current, filepath.Join(rollback, dir)); err != nil {
			return err
		}
	}
	if err := errors.Join(syncDirectory(rollback), syncDirectory(root)); err != nil {
		return err
	}
	for _, dir := range dataDirs {
		if err := os.Rename(filepath.Join(stage, dir), filepath.Join(root, dir)); err != nil {
			return err
		}
	}
	return syncDirectory(root)
}

// Recover removes the remains of an interrupted restore. If the restore did
// not reach its commit point, Recover puts the previous data back. The names in
// keep are work directories that are still in use.
func Recover(root string, keep ...string) error {
	entries, err := os.ReadDir(root)
	if errors.Is(err, os.ErrNotExist) {
		return nil
	}
	if err != nil {
		return err
	}
	rollback := filepath.Join(root, rollbackName)
	for _, dir := range dataDirs {
		previous := filepath.Join(rollback, dir)
		if _, err := os.Stat(previous); errors.Is(err, os.ErrNotExist) {
			continue
		} else if err != nil {
			return err
		}
		current := filepath.Join(root, dir)
		if err := os.RemoveAll(current); err != nil {
			return err
		}
		if err := os.Rename(previous, current); err != nil {
			return err
		}
	}
	// The previous data must be durable in its place before its rollback goes.
	if err := syncDirectory(root); err != nil {
		return err
	}
	for _, entry := range entries {
		name := entry.Name()
		stale := name == rollbackName || name == completedName || strings.HasPrefix(name, stagePrefix)
		if !stale || slices.Contains(keep, name) {
			continue
		}
		if err := os.RemoveAll(filepath.Join(root, name)); err != nil {
			return err
		}
	}
	return nil
}

// syncTree syncs root and each directory in it. Each writer syncs its own files.
func syncTree(root string) error {
	return filepath.WalkDir(root, func(name string, entry fs.DirEntry, err error) error {
		if err != nil || !entry.IsDir() {
			return err
		}
		return syncDirectory(name)
	})
}

func syncDirectory(name string) error {
	directory, err := os.Open(name)
	if err != nil {
		return err
	}
	return errors.Join(directory.Sync(), directory.Close())
}

func validDataPath(name string) bool {
	dir, ext := path.Dir(name), strings.ToLower(path.Ext(name))
	if name == "models/"+assets.ModelLibraryFilename {
		return true
	}
	if strings.HasPrefix(name, "models/") && ext == ".nam" {
		for _, part := range strings.Split(name, "/") {
			if part == "" || strings.HasPrefix(part, ".") || strings.Contains(part, "\\") {
				return false
			}
		}
		return true
	}
	return dir == "irs" && ext == ".wav" || dir == "reverb-irs" && ext == ".wav" || presetPath.MatchString(name)
}
