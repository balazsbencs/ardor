import { readFileSync } from "node:fs";
import { resolve } from "node:path";
import { describe, expect, it } from "vitest";
import type { Asset, Preset } from "../../api/types";
import { validatePreset, type AssetInventory } from "./presetValidation";

type ContractCorpus = {
  assets: {
    models: string[];
    irs: string[];
    reverbIrs: string[];
  };
  cases: Array<{
    name: string;
    expectValid: boolean;
    preset: Preset;
  }>;
};

const corpusPath = resolve(__dirname, "../../../../../tests/fixtures/preset-contract/corpus.json");
const corpus = JSON.parse(readFileSync(corpusPath, "utf8")) as ContractCorpus;

function makeAsset(kind: Asset["kind"], path: string): Asset {
  const filename = path.split("/").pop() ?? path;
  return {
    id: filename,
    kind,
    filename,
    path,
    sizeBytes: 1024,
  };
}

const fixtureAssets: AssetInventory = {
  models: corpus.assets.models.map((path) => makeAsset("model", path)),
  irs: corpus.assets.irs.map((path) => makeAsset("ir", path)),
  reverbIrs: corpus.assets.reverbIrs.map((path) => makeAsset("reverb-ir", path)),
};

describe("cross-language preset validation contract corpus", () => {
  for (const testCase of corpus.cases) {
    it(`${testCase.name} (${testCase.expectValid ? "valid" : "invalid"})`, () => {
      const result = validatePreset(testCase.preset, fixtureAssets);
      expect(
        result.canSave,
        `${testCase.name} issues: ${JSON.stringify(result.issues)}`,
      ).toBe(testCase.expectValid);
    });
  }
});
