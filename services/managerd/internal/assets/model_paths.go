package assets

import (
	"crypto/rand"
	"encoding/hex"
	"errors"
	"io"
	"os"
	"path"
	"strings"
	"unicode"
)

func validModelID(id string) bool {
	if !strings.EqualFold(path.Ext(id), ".nam") || strings.ContainsAny(id, "\\") || strings.ContainsFunc(id, unicode.IsControl) {
		return false
	}
	for _, part := range strings.Split(id, "/") {
		if part == "" || strings.HasPrefix(part, ".") {
			return false
		}
	}
	return true
}

func UploadFilename(filename string, kind Kind) (string, error) {
	if kind == KindModel && strings.Contains(filename, "/") {
		if !validModelID(filename) {
			return "", errors.New("invalid model path")
		}
		return filename, nil
	}
	return SanitizeFilename(filename, kind)
}

func (s Store) saveNestedModel(id string, reader io.Reader, overwrite bool) (Info, error) {
	if !validModelID(id) {
		return Info{}, errors.New("invalid model path")
	}
	dir := s.dir(KindModel)
	if err := os.MkdirAll(dir, 0755); err != nil {
		return Info{}, err
	}
	root, err := os.OpenRoot(dir)
	if err != nil {
		return Info{}, err
	}
	defer root.Close()
	parent := path.Dir(id)
	if err := root.MkdirAll(parent, 0755); err != nil {
		return Info{}, err
	}
	var nonce [16]byte
	if _, err := rand.Read(nonce[:]); err != nil {
		return Info{}, err
	}
	tmp := path.Join(parent, ".upload-"+hex.EncodeToString(nonce[:]))
	file, err := root.OpenFile(tmp, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0644)
	if err != nil {
		return Info{}, err
	}
	defer root.Remove(tmp)
	size, err := io.Copy(file, reader)
	if err == nil {
		err = file.Sync()
	}
	closeErr := file.Close()
	if err = errors.Join(err, closeErr); err != nil {
		return Info{}, err
	}
	if overwrite {
		err = root.Rename(tmp, id)
	} else {
		err = root.Link(tmp, id)
		if errors.Is(err, os.ErrExist) {
			return Info{}, ErrExists
		}
	}
	if err != nil {
		return Info{}, err
	}
	return Info{ID: id, Kind: jsonKind(KindModel), Filename: path.Base(id), Path: "models/" + id,
		SizeBytes: size, NAM: readNAMInfo(dir, id)}, nil
}
