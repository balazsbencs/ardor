package buildinfo

import (
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"os"
	"strings"

	"ardor.local/managerd/internal/update"
)

var (
	Version = "0.0.0"
	Commit  = "unknown"
)

type Info struct {
	SoftwareVersion string `json:"softwareVersion"`
	BuildCommit     string `json:"buildCommit"`
	BaseVersion     string `json:"baseSystemVersion"`
	UpdaterVersion  string `json:"updaterVersion"`
}

type releaseMetadata struct {
	Version string `json:"version"`
	Commit  string `json:"commit"`
}

func Load(activeManifestPath, baseMetadataPath string) (Info, error) {
	base := releaseMetadata{Version: Version, Commit: Commit}
	if err := readMetadata(baseMetadataPath, &base); err != nil && !errors.Is(err, os.ErrNotExist) {
		return Info{}, fmt.Errorf("read base release metadata: %w", err)
	}
	active := base
	if activeManifestPath != "" {
		if err := readMetadata(activeManifestPath, &active); err != nil {
			// A power loss can damage the manifest. The manager must start, because
			// the player needs it to install the next update.
			log.Printf("read active release metadata, using the built-in version %s: %v", Version, err)
			active = releaseMetadata{Version: Version, Commit: Commit}
		}
	}
	if _, err := update.ParseVersion(base.Version); err != nil {
		return Info{}, fmt.Errorf("base release version: %w", err)
	}
	if _, err := update.ParseVersion(active.Version); err != nil {
		return Info{}, fmt.Errorf("active release version: %w", err)
	}
	return Info{
		SoftwareVersion: active.Version,
		BuildCommit:     active.Commit,
		BaseVersion:     base.Version,
		UpdaterVersion:  update.UpdaterVersion,
	}, nil
}

func readMetadata(path string, result *releaseMetadata) error {
	if path == "" {
		return os.ErrNotExist
	}
	file, err := os.Open(path)
	if err != nil {
		return err
	}
	defer file.Close()
	decoder := json.NewDecoder(io.LimitReader(file, 64<<10))
	var decoded releaseMetadata
	if err := decoder.Decode(&decoded); err != nil {
		return err
	}
	var extra any
	if err := decoder.Decode(&extra); !errors.Is(err, io.EOF) {
		return errors.New("release metadata must contain exactly one JSON value")
	}
	if strings.TrimSpace(decoded.Commit) == "" {
		return errors.New("release metadata commit is empty")
	}
	if _, err := update.ParseVersion(decoded.Version); err != nil {
		return fmt.Errorf("release version: %w", err)
	}
	*result = decoded
	return nil
}
