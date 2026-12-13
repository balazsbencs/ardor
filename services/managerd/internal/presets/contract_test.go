package presets

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
)

type contractCorpus struct {
	Cases []struct {
		Name        string `json:"name"`
		ExpectValid bool   `json:"expectValid"`
		Preset      Preset `json:"preset"`
	} `json:"cases"`
}

func TestPresetValidationContractCorpus(t *testing.T) {
	corpusPath := filepath.Join("..", "..", "..", "..", "tests", "fixtures", "preset-contract", "corpus.json")
	body, err := os.ReadFile(corpusPath)
	if err != nil {
		t.Fatalf("read contract corpus %s: %v", corpusPath, err)
	}
	var corpus contractCorpus
	if err := json.Unmarshal(body, &corpus); err != nil {
		t.Fatalf("decode contract corpus: %v", err)
	}
	if len(corpus.Cases) == 0 {
		t.Fatal("contract corpus has no cases")
	}
	for _, tc := range corpus.Cases {
		t.Run(tc.Name, func(t *testing.T) {
			err := Validate(tc.Preset)
			if tc.ExpectValid && err != nil {
				t.Fatalf("expected valid preset, got error: %v", err)
			}
			if !tc.ExpectValid && err == nil {
				t.Fatalf("expected invalid preset to be rejected, but Validate succeeded")
			}
		})
	}
}
