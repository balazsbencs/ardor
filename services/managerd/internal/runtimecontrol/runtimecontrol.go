package runtimecontrol

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"
)

const (
	TypeReloadAssets = "reload_assets"
	TypeApplyPreset  = "apply_preset"
	TypeRecallScene  = "recall_scene"
)

type Command struct {
	ID         string `json:"id,omitempty"`
	Type       string `json:"type"`
	Bank       int    `json:"bank"`
	Slot       int    `json:"slot"`
	Generation uint64 `json:"generation,omitempty"`
	SceneID    string `json:"sceneId,omitempty"`
	RequestID  string `json:"requestId,omitempty"`
	Revision   string `json:"revision,omitempty"`
}

type ApplyStatus struct {
	ID        string `json:"id"`
	State     string `json:"state"`
	Bank      int    `json:"bank"`
	Slot      int    `json:"slot"`
	Message   string `json:"message,omitempty"`
	UpdatedAt string `json:"updatedAt,omitempty"`
}

type SceneRecallStatus struct {
	RequestID string `json:"requestId"`
	SceneID   string `json:"sceneId"`
	State     string `json:"state"`
	Message   string `json:"message,omitempty"`
}

type ActivePreset struct {
	ActivationID           string              `json:"activationId,omitempty"`
	LiveParameterPreview   bool                `json:"liveParameterPreview,omitempty"`
	PreviewActive          bool                `json:"previewActive,omitempty"`
	Bank                   int                 `json:"bank"`
	Slot                   int                 `json:"slot"`
	Name                   string              `json:"name,omitempty"`
	UpdatedAt              string              `json:"updatedAt,omitempty"`
	Generation             uint64              `json:"generation,omitempty"`
	LiveSceneID            string              `json:"liveSceneId,omitempty"`
	LiveSceneIndex         *int                `json:"liveSceneIndex,omitempty"`
	Revision               string              `json:"revision,omitempty"`
	StoredRevisionMatches  bool                `json:"storedRevisionMatches,omitempty"`
	SceneIDs               []string            `json:"sceneIds,omitempty"`
	DestinationSceneID     string              `json:"destinationSceneId,omitempty"`
	SceneRecallBlocked     string              `json:"sceneRecallBlocked,omitempty"`
	SceneTransitioning     bool                `json:"sceneTransitioning,omitempty"`
	SceneTransitionPercent int                 `json:"sceneTransitionPercent"`
	SceneAltered           bool                `json:"sceneAltered,omitempty"`
	SceneRecalls           []SceneRecallStatus `json:"sceneRecalls,omitempty"`
}

// Store reads and writes ephemeral runtime IPC files inside one directory
// (typically /run/ardor-pedal on tmpfs on device, or <dataRoot>/runtime in dev).
type Store struct {
	dir string
}

func NewStore(runtimeDir string) Store {
	return Store{dir: runtimeDir}
}

func ResolveDir(dataRoot, runtimeDir string) string {
	if strings.TrimSpace(runtimeDir) != "" {
		return runtimeDir
	}
	return filepath.Join(dataRoot, "runtime")
}

func (store Store) Dir() string {
	return store.dir
}

func (store Store) QueueAssetReload() error {
	return store.queue(Command{Type: TypeReloadAssets})
}

func (store Store) QueueApplyPreset(bank, slot int) error {
	_, err := store.QueueApplyPresetWithID(bank, slot)
	return err
}

func (store Store) QueueApplyPresetWithID(bank, slot int) (string, error) {
	return store.QueueApplyPresetSceneWithID(bank, slot, "", "")
}

func (store Store) QueueApplyPresetSceneWithID(bank, slot int, sceneID, revision string) (string, error) {
	id := fmt.Sprintf("apply-%d", time.Now().UnixNano())
	status := ApplyStatus{
		ID:        id,
		State:     "pending",
		Bank:      bank,
		Slot:      slot,
		UpdatedAt: time.Now().UTC().Format(time.RFC3339Nano),
	}
	if err := store.writeApplyStatus(status); err != nil {
		return "", err
	}
	if err := store.queue(Command{ID: id, Type: TypeApplyPreset, Bank: bank, Slot: slot, SceneID: sceneID, Revision: revision}); err != nil {
		status.State = "rejected"
		status.Message = err.Error()
		status.UpdatedAt = time.Now().UTC().Format(time.RFC3339Nano)
		_ = store.writeApplyStatus(status)
		return "", err
	}
	return id, nil
}

// QueueSceneRecall publishes a generation-bound, ephemeral performance command.
// Scene recalls deliberately use a separate mailbox from durable control-plane
// commands so they cannot be replayed as preset work after a restart.
func (store Store) QueueSceneRecall(generation uint64, sceneID, requestID string) error {
	if generation == 0 || sceneID == "" || requestID == "" {
		return fmt.Errorf("scene recall requires generation, scene id, and request id")
	}
	return queueAt(filepath.Join(store.dir, "live-commands"), Command{
		Type: TypeRecallScene, Generation: generation, SceneID: sceneID, RequestID: requestID,
	})
}

func (store Store) ReadApplyStatus(id string) (ApplyStatus, error) {
	if !validApplyID(id) {
		return ApplyStatus{}, os.ErrNotExist
	}
	body, err := os.ReadFile(filepath.Join(store.dir, "apply-results", id+".json"))
	if err != nil {
		return ApplyStatus{}, err
	}
	var status ApplyStatus
	if err := json.Unmarshal(body, &status); err != nil {
		return ApplyStatus{}, err
	}
	if status.ID != id {
		return ApplyStatus{}, fmt.Errorf("apply status id mismatch")
	}
	return status, nil
}

func (store Store) ReadActivePreset() (ActivePreset, error) {
	body, err := os.ReadFile(filepath.Join(store.dir, "active-preset.json"))
	if err != nil {
		return ActivePreset{}, err
	}
	var active ActivePreset
	if err := json.Unmarshal(body, &active); err != nil {
		return ActivePreset{}, err
	}
	return active, nil
}

func (store Store) queue(command Command) error {
	return queueAt(filepath.Join(store.dir, "commands"), command)
}

func (store Store) writeApplyStatus(status ApplyStatus) error {
	directory := filepath.Join(store.dir, "apply-results")
	if err := os.MkdirAll(directory, 0o755); err != nil {
		return err
	}
	return writeJSONAtomic(filepath.Join(directory, status.ID+".json"), status)
}

func QueueAssetReload(dataRoot string) error {
	return NewStore(filepath.Join(dataRoot, "runtime")).QueueAssetReload()
}

func QueueApplyPreset(dataRoot string, bank, slot int) error {
	return NewStore(filepath.Join(dataRoot, "runtime")).QueueApplyPreset(bank, slot)
}

func QueueApplyPresetWithID(dataRoot string, bank, slot int) (string, error) {
	return NewStore(filepath.Join(dataRoot, "runtime")).QueueApplyPresetWithID(bank, slot)
}

func QueueApplyPresetSceneWithID(dataRoot string, bank, slot int, sceneID, revision string) (string, error) {
	return NewStore(filepath.Join(dataRoot, "runtime")).QueueApplyPresetSceneWithID(bank, slot, sceneID, revision)
}

func QueueSceneRecall(dataRoot string, generation uint64, sceneID, requestID string) error {
	return NewStore(filepath.Join(dataRoot, "runtime")).QueueSceneRecall(generation, sceneID, requestID)
}

func ReadApplyStatus(dataRoot, id string) (ApplyStatus, error) {
	return NewStore(filepath.Join(dataRoot, "runtime")).ReadApplyStatus(id)
}

func ReadActivePreset(dataRoot string) (ActivePreset, error) {
	return NewStore(filepath.Join(dataRoot, "runtime")).ReadActivePreset()
}

func queueAt(directory string, command Command) error {
	if err := os.MkdirAll(directory, 0o755); err != nil {
		return err
	}

	temporary, err := os.CreateTemp(directory, ".command-*.tmp")
	if err != nil {
		return err
	}
	temporaryPath := temporary.Name()
	defer os.Remove(temporaryPath)

	if err := json.NewEncoder(temporary).Encode(command); err != nil {
		temporary.Close()
		return err
	}
	if err := temporary.Sync(); err != nil {
		temporary.Close()
		return err
	}
	if err := temporary.Close(); err != nil {
		return err
	}

	finalPath := filepath.Join(directory, fmt.Sprintf("command-%020d-%s.json", time.Now().UnixNano(), filepath.Base(temporaryPath)))
	return os.Rename(temporaryPath, finalPath)
}

func writeJSONAtomic(path string, value any) error {
	directory := filepath.Dir(path)
	if err := os.MkdirAll(directory, 0o755); err != nil {
		return err
	}
	temporary, err := os.CreateTemp(directory, ".status-*.tmp")
	if err != nil {
		return err
	}
	temporaryPath := temporary.Name()
	defer os.Remove(temporaryPath)
	if err := json.NewEncoder(temporary).Encode(value); err != nil {
		_ = temporary.Close()
		return err
	}
	if err := temporary.Sync(); err != nil {
		_ = temporary.Close()
		return err
	}
	if err := temporary.Close(); err != nil {
		return err
	}
	return os.Rename(temporaryPath, path)
}

func validApplyID(id string) bool {
	if !strings.HasPrefix(id, "apply-") || len(id) <= len("apply-") {
		return false
	}
	for _, character := range id[len("apply-"):] {
		if character < '0' || character > '9' {
			return false
		}
	}
	return true
}
