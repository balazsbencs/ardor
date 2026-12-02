package assets

import (
	"encoding/json"
	"errors"
	"io"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"unicode"
	"unicode/utf8"
)

const ModelLibraryFilename = ".ardor-library.json"

type ModelLibrary struct {
	Revision  int               `json:"revision"`
	Version   int               `json:"version"`
	Names     map[string]string `json:"names"`
	Favorites []string          `json:"favorites"`
}

type ModelEdit struct {
	Revision    *int    `json:"revision,omitempty"`
	DisplayName *string `json:"displayName,omitempty"`
	Favorite    *bool   `json:"favorite,omitempty"`
	Move        int     `json:"move,omitempty"`
}

func (edit ModelEdit) Present() bool {
	return edit.DisplayName != nil || edit.Favorite != nil || edit.Move != 0
}

var modelLibraryMu sync.Mutex
var ErrLibraryRevision = errors.New("NAM library changed. Refresh and try again.")

func readModelLibrary(dir string) (ModelLibrary, error) {
	library := ModelLibrary{Version: 1, Names: map[string]string{}, Favorites: []string{}}
	root, err := os.OpenRoot(dir)
	if errors.Is(err, os.ErrNotExist) {
		return library, nil
	}
	if err != nil {
		return library, err
	}
	defer root.Close()
	file, err := root.Open(ModelLibraryFilename)
	if errors.Is(err, os.ErrNotExist) {
		return library, nil
	}
	if err != nil {
		return library, err
	}
	defer file.Close()
	const maxLibraryBytes = 2 << 20
	data, err := io.ReadAll(io.LimitReader(file, maxLibraryBytes+1))
	if err != nil {
		return library, err
	}
	if len(data) > maxLibraryBytes {
		return ModelLibrary{}, errors.New("NAM library metadata is too large")
	}
	if err := json.Unmarshal(data, &library); err != nil || library.Version != 1 {
		return ModelLibrary{}, errors.New("invalid NAM library metadata")
	}
	if library.Names == nil {
		library.Names = map[string]string{}
	}
	for id, name := range library.Names {
		if !validModelID(id) || utf8.RuneCountInString(name) > 48 || strings.ContainsFunc(name, unicode.IsControl) {
			return ModelLibrary{}, errors.New("invalid NAM library display name")
		}
	}
	seen := map[string]bool{}
	for _, id := range library.Favorites {
		if !validModelID(id) || seen[id] {
			return ModelLibrary{}, errors.New("invalid NAM library favorite")
		}
		seen[id] = true
	}
	return library, nil
}

func ValidateModelLibrary(dir string) error {
	_, err := readModelLibrary(dir)
	return err
}

func (s Store) EditModel(kind Kind, id string, edit ModelEdit) error {
	if kind != KindModel || !validModelID(id) || edit.Move < -1 || edit.Move > 1 {
		return errors.New("invalid NAM library edit")
	}
	modelLibraryMu.Lock()
	defer modelLibraryMu.Unlock()
	dir := s.dir(KindModel)
	root, err := os.OpenRoot(dir)
	if err != nil {
		return err
	}
	defer root.Close()
	info, err := root.Lstat(id)
	if err != nil {
		return err
	}
	if !info.Mode().IsRegular() {
		return errors.New("model must be a regular file")
	}
	library, err := readModelLibrary(dir)
	if err != nil {
		return err
	}
	if edit.Revision != nil && *edit.Revision != library.Revision {
		return ErrLibraryRevision
	}
	library.Favorites = slices.DeleteFunc(library.Favorites, func(id string) bool {
		if !validModelID(id) {
			return true
		}
		info, err := root.Lstat(id)
		return err != nil || !info.Mode().IsRegular()
	})
	library.Revision++
	if edit.DisplayName != nil {
		name := strings.TrimSpace(*edit.DisplayName)
		if utf8.RuneCountInString(name) > 48 || strings.ContainsFunc(name, unicode.IsControl) {
			return errors.New("display name must be at most 48 characters without control characters")
		}
		if name == "" {
			delete(library.Names, id)
		} else {
			library.Names[id] = name
		}
	}
	index := slices.Index(library.Favorites, id)
	if edit.Favorite != nil {
		switch {
		case *edit.Favorite && index < 0:
			index = len(library.Favorites)
			library.Favorites = append(library.Favorites, id)
		case !*edit.Favorite && index >= 0:
			library.Favorites = slices.Delete(library.Favorites, index, index+1)
			index = -1
		}
	}
	next := index + edit.Move
	if index >= 0 && next >= 0 && next < len(library.Favorites) {
		library.Favorites[index], library.Favorites[next] = library.Favorites[next], library.Favorites[index]
	}
	tmp, err := os.CreateTemp(dir, ".library-*.tmp")
	if err != nil {
		return err
	}
	defer os.Remove(tmp.Name())
	err = json.NewEncoder(tmp).Encode(library)
	if err == nil {
		err = tmp.Sync()
	}
	if err = errors.Join(err, tmp.Close()); err != nil {
		return err
	}
	return root.Rename(filepath.Base(tmp.Name()), ModelLibraryFilename)
}
