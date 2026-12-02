package assets

import (
	"errors"
	"io"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"unicode"
)

var ErrExists = errors.New("asset already exists")

type Kind string

const (
	KindModel    Kind = "model"
	KindIR       Kind = "ir"
	KindReverbIR Kind = "reverb-ir"
)

type Info struct {
	LibraryRevision int      `json:"libraryRevision,omitempty"`
	DisplayName     string   `json:"displayName,omitempty"`
	FavoriteRank    int      `json:"favoriteRank,omitempty"`
	LibraryEditable bool     `json:"libraryEditable,omitempty"`
	ID              string   `json:"id"`
	Kind            string   `json:"kind"`
	Filename        string   `json:"filename"`
	Path            string   `json:"path"`
	SizeBytes       int64    `json:"sizeBytes"`
	NAM             *NAMInfo `json:"nam,omitempty"`
}

type Store struct {
	root string
}

func NewStore(root string) Store {
	return Store{root: root}
}

func SanitizeFilename(filename string, kind Kind) (string, error) {
	base := filepath.Base(strings.ReplaceAll(filename, "\\", "/"))
	originalExt := filepath.Ext(base)
	ext := strings.ToLower(originalExt)
	if ext == "" {
		return "", errors.New("asset filename must include extension")
	}
	if ext != extension(kind) {
		return "", errors.New("asset extension does not match endpoint")
	}
	stem := strings.TrimSuffix(base, originalExt)
	var out strings.Builder
	for _, r := range stem {
		if unicode.IsLetter(r) || unicode.IsDigit(r) || r == '_' || r == '-' || r == '.' {
			out.WriteRune(r)
		} else {
			out.WriteByte('_')
		}
	}
	clean := out.String()
	if clean == "" || clean == "." || clean == ".." {
		return "", errors.New("asset filename is empty after sanitization")
	}
	return clean + ext, nil
}

func (s Store) List(kind Kind) ([]Info, error) {
	dir := s.dir(kind)
	if kind == KindModel {
		return listModels(dir)
	}
	entries, err := os.ReadDir(dir)
	if errors.Is(err, os.ErrNotExist) {
		return []Info{}, nil
	}
	if err != nil {
		return nil, err
	}
	infos := make([]Info, 0, len(entries))
	for _, entry := range entries {
		if entry.IsDir() || strings.ToLower(filepath.Ext(entry.Name())) != extension(kind) {
			continue
		}
		stat, err := entry.Info()
		if err != nil {
			return nil, err
		}
		info := Info{
			ID: entry.Name(), Kind: jsonKind(kind), Filename: entry.Name(),
			Path: s.rel(kind, entry.Name()), SizeBytes: stat.Size(),
		}
		infos = append(infos, info)
	}
	sort.Slice(infos, func(i, j int) bool { return infos[i].Filename < infos[j].Filename })
	return infos, nil
}

func listModels(dir string) ([]Info, error) {
	infos := []Info{}
	library, metadataErr := readModelLibrary(dir)
	ranks := make(map[string]int, len(library.Favorites))
	for index, id := range library.Favorites {
		ranks[id] = index + 1
	}
	err := filepath.WalkDir(dir, func(filename string, entry os.DirEntry, err error) error {
		if filename == dir && errors.Is(err, os.ErrNotExist) {
			return nil
		}
		if err != nil {
			return err
		}
		if filename == dir {
			return nil
		}
		if strings.HasPrefix(entry.Name(), ".") || strings.Contains(entry.Name(), "\\") {
			if entry.IsDir() {
				return filepath.SkipDir
			}
			return nil
		}
		if !entry.Type().IsRegular() || !strings.EqualFold(filepath.Ext(entry.Name()), ".nam") {
			return nil
		}
		rel, err := filepath.Rel(dir, filename)
		if err != nil {
			return err
		}
		info, err := entry.Info()
		if err != nil {
			return err
		}
		id := filepath.ToSlash(rel)
		infos = append(infos, Info{
			ID: id, Kind: jsonKind(KindModel), Filename: entry.Name(), Path: "models/" + id,
			SizeBytes: info.Size(), NAM: readNAMInfo(dir, rel),
			DisplayName: library.Names[id], FavoriteRank: ranks[id], LibraryEditable: metadataErr == nil, LibraryRevision: library.Revision,
		})
		return nil
	})
	return infos, err
}

func (s Store) Save(kind Kind, filename string, r io.Reader, overwrite bool) (Info, error) {
	if kind == KindModel && strings.Contains(filename, "/") {
		return s.saveNestedModel(filename, r, overwrite)
	}
	safe, err := SanitizeFilename(filename, kind)
	if err != nil {
		return Info{}, err
	}
	dir := s.dir(kind)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return Info{}, err
	}
	finalPath := filepath.Join(dir, safe)
	tmpPath := finalPath + ".tmp"
	if !overwrite {
		if _, err := os.Stat(finalPath); err == nil {
			return Info{}, ErrExists
		} else if !errors.Is(err, os.ErrNotExist) {
			return Info{}, err
		}
	}
	tmp, err := os.OpenFile(tmpPath, os.O_CREATE|os.O_WRONLY|os.O_TRUNC, 0o644)
	if err != nil {
		return Info{}, err
	}
	if _, err := io.Copy(tmp, r); err != nil {
		_ = tmp.Close()
		_ = os.Remove(tmpPath)
		return Info{}, err
	}
	if err := tmp.Sync(); err != nil {
		_ = tmp.Close()
		_ = os.Remove(tmpPath)
		return Info{}, err
	}
	if err := tmp.Close(); err != nil {
		_ = os.Remove(tmpPath)
		return Info{}, err
	}
	if err := os.Rename(tmpPath, finalPath); err != nil {
		_ = os.Remove(tmpPath)
		return Info{}, err
	}
	stat, err := os.Stat(finalPath)
	if err != nil {
		return Info{}, err
	}
	info := Info{ID: safe, Kind: jsonKind(kind), Filename: safe, Path: s.rel(kind, safe), SizeBytes: stat.Size()}
	if kind == KindModel {
		info.NAM = readNAMInfo(s.dir(kind), safe)
	}
	return info, nil
}

func (s Store) Delete(kind Kind, id string) error {
	if kind == KindModel && strings.Contains(id, "/") {
		if !validModelID(id) {
			return errors.New("invalid model path")
		}
		root, err := os.OpenRoot(s.dir(kind))
		if err != nil {
			return err
		}
		defer root.Close()
		return root.Remove(id)
	}
	if id == "" || filepath.Base(id) != id || strings.Contains(id, "..") {
		return errors.New("invalid asset id")
	}
	return os.Remove(filepath.Join(s.dir(kind), id))
}

// Rename changes the durable filename used by presets. Callers that persist
// preset references must replace Info.Path with the returned path as part of
// the same management operation.
func (s Store) Rename(kind Kind, id, filename string) (Info, error) {
	if id == "" || filepath.Base(id) != id || strings.ContainsAny(id, "/\\") || strings.Contains(id, "..") {
		return Info{}, errors.New("invalid asset id")
	}
	safe, err := SanitizeFilename(filename, kind)
	if err != nil {
		return Info{}, err
	}
	// Rename IDs use the same single-component contract as Delete. Check both
	// separators explicitly, independent of the host's filepath conventions.
	if strings.ContainsAny(safe, "/\\") || strings.Contains(safe, "..") {
		return Info{}, errors.New("invalid asset filename")
	}
	oldPath := filepath.Join(s.dir(kind), id)
	stat, err := os.Stat(oldPath)
	if err != nil {
		return Info{}, err
	}
	if !stat.Mode().IsRegular() {
		return Info{}, errors.New("asset is not a regular file")
	}
	if safe != id {
		newPath := filepath.Join(s.dir(kind), safe)
		if _, err := os.Stat(newPath); err == nil {
			return Info{}, ErrExists
		} else if !errors.Is(err, os.ErrNotExist) {
			return Info{}, err
		}
		if err := os.Rename(oldPath, newPath); err != nil {
			return Info{}, err
		}
	}
	info := Info{ID: safe, Kind: jsonKind(kind), Filename: safe, Path: s.rel(kind, safe), SizeBytes: stat.Size()}
	if kind == KindModel {
		info.NAM = readNAMInfo(s.dir(kind), safe)
	}
	return info, nil
}

func (s Store) dir(kind Kind) string {
	switch kind {
	case KindModel:
		return filepath.Join(s.root, "models")
	case KindReverbIR:
		return filepath.Join(s.root, "reverb-irs")
	default:
		return filepath.Join(s.root, "irs")
	}
}

func (s Store) rel(kind Kind, name string) string {
	switch kind {
	case KindModel:
		return "models/" + name
	case KindReverbIR:
		return "reverb-irs/" + name
	default:
		return "irs/" + name
	}
}

func extension(kind Kind) string {
	if kind == KindModel {
		return ".nam"
	}
	return ".wav"
}

func jsonKind(kind Kind) string {
	if kind == KindModel {
		return "model"
	}
	return "ir"
}
