# Run 3 tokenizer v0002 integration (codex/run3-tokenizer-v0002-integration)

Base: `codex/run3-tokenizer-v0002` @ `12a71ed`. Merged: `trained_tokenizer` @ `4684fc4` (converter whitespace fix).
No retraining, no corpus regeneration, no deployment. Release and CPU only.

## Commits

| Commit | Content |
|---|---|
| `dc2ddc6` | Merge 4684fc4. F1+F2: the one-argument `NormalizeForTokenizer` body is restored byte-for-byte to 3b70a19 (legacy english_project_v1), and `#include <cctype>` is restored. 4684fc4's `NormalizeStylePreserving`, `IsSupportedNormalizerName` and the name dispatcher are kept. `LoadTokenizerIdentity` is the union of both sides: v0002's model SHA-256 and declared `model_sha256` check, plus 4684fc4's fail-closed `normalizer_name`. |
| `153d732` | F3–F6 (see below). |
| `0275239` | `LoadFromFile` also checks `learned_vocab_size` and `special_token_count` against the model. |
| `e56b0c1` | Tests, golden token-ID fixtures, the stale taxonomy test fix. |

## Behaviour

- **SharedTokenizer (F3)**
  - `LoadFromFile(model)` reads `normalizer_name` from the `shared_tokenizer.manifest.json` next to the model. `LoadFromFile(model, manifest)` takes the manifest path explicitly.
  - Loading fails closed on any of the following:
    - the manifest is missing;
    - `normalizer_name` is missing, empty, unsupported or duplicated;
    - `tokenizer_type` is not `sentencepiece_bpe_v1`;
    - `model_sha256` does not match the model;
    - `learned_vocab_size` or `special_token_count` does not match the model;
    - the model is a legacy text model.
  - `LoadFromString(serialized, normalizerName)` requires a supported name.
  - `Encode` applies the tokenizer's own normalizer. `EncodeNormalized` is unchanged.
  - The default for legacy text models is `english_project_v1`.
- **Converter**
  - Every tokenizer load passes the identity's manifest: the main load, file workers and section workers.
  - Each load asserts `GetNormalizerName() == identity.normalizerName`.
- **Inspect tool (F4)**
  - `--manifest <path>` is optional.
  - The tool prints `normalizer_name:` and normalizes with the tokenizer's own normalizer.
  - There is no override.
  - A missing or bad manifest exits 1.
- **Training (F5)**
  - `TokenizerTrainingConfig::normalizerName` defaults to `run3_style_preserving_v1`. Any other value is refused before indexing or training, because `BuildNormalizerRulesJson` is hard-coded for run3.
  - All six normalization call sites use the dispatcher:
    - held-out text
    - the sentence iterator
    - the corpus index scan
    - the corpus build
    - SentencePiece training
    - report samples
  - `manifest.normalizerName` is taken from the config, and the code asserts that the tokenizer's normalizer matches it.
  - Training semantics are unchanged: the 12a71ed BOM+CRLF `ReplaceAll` body is equal to `NormalizeStylePreserving`, and a test covers this.
  - The rules JSON hash is pinned to `e4324725…7dc3`.
  - The config JSON still writes the literal `"normalizer": "run3_style_preserving_v1"`, so the config bytes are unchanged.
- **Parquet (F6)**
  - `ParquetIngestConfig::normalizerName` defaults to `english_project_v1`, and only that value is accepted. Any other value is refused before discovery, so no output is created.
  - The normalizer is recorded as `normalizer_name` in the progress file and the manifest, and as `- normalizer:` in the report.
  - Resume refuses a checkpoint whose `normalizer_name` is missing or mismatched. This check runs before shard truncation.
  - There is no CLI flag, because the normalizer is legacy-only.

## Exact commands

The build is in the worktree `C:\MINA\tokenizer-int`. `vcpkg_installed` is a junction to `C:\MINA\tokenizer\vcpkg_installed`.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DCMAKE_TOOLCHAIN_FILE=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\vcpkg\scripts\buildsystems\vcpkg.cmake" -DVCPKG_MANIFEST_INSTALL=OFF "-DVCPKG_INSTALLED_DIR=C:\MINA\tokenizer\vcpkg_installed" -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build --config Release --parallel
$env:PATH = 'C:\MINA\tokenizer\vcpkg_installed\x64-windows\bin;' + $env:PATH
build\Release\tokenizer_tests.exe
$env:MINA_TOKENIZER_PIN_C5A9EBBF = '1'; build\Release\tokenizer_tests.exe
build\Release\token_conversion_tests.exe
python -P scripts\verify_converter_style_preserving.py --new-exe build\Release\tokenizer_convert_tool.exe --old-exe <12a71ed Release>\tokenizer_convert_tool.exe --v0002-dir D:\TokenizerRun3Output\manifests\tokenizer\tokenizer-v0002-c5a9ebbf --v0001-dir C:\MINA\tokenizer-int\manifests\tokenizer --vcpkg-bin C:\MINA\tokenizer\vcpkg_installed\x64-windows\bin --scratch <scratch> --result-json <scratch>\result.json
```

To re-capture the golden fixtures from the reference builds (Release 4684fc4 for v0001, Release 12a71ed for v0002):

```powershell
python -P scripts\golden_token_ids\make_golden_inputs.py
python -P scripts\golden_token_ids\capture_golden_token_ids.py --inspect-exe <ref>\tokenizer_inspect_tool.exe --model <model> --inputs tests\fixtures\golden_token_ids\inputs --label <label> --output <tsv> --dll-dir C:\MINA\tokenizer\vcpkg_installed\x64-windows\bin
```

The reference inspect tools have these hashes:

- 4684fc4: `d55ceaed8b4634529f260dd143f9979b6502a797e97d507adba52f70183813a9`
- 12a71ed: `174d602a3abeeb0962558155f0d3d640452b4301f747e7fcce717cee1f8e17dc`

## Results

- **Baseline at 12a71ed**
  - `token_conversion_tests`: pass.
  - `tokenizer_tests`: **FAIL** with "Run 3 taxonomy should contain sixteen categories."
  - Cause: 12a71ed added a 17th category, Operational Mode / Containment, with 56 tokens, but did not update the test. The total of 508 architectural tokens matches the c5a9ebbf manifest's `architectural_special_token_count`. The test is fixed in `e56b0c1`.
- **Integration (`e56b0c1` + docs)**
  - `tokenizer_tests`: all tests passed. This includes the golden IDs for v0001 and v0002, which reproduce exactly (14/14 each).
  - `tokenizer_tests` with `MINA_TOKENIZER_PIN_C5A9EBBF=1`: all tests passed, pin test ran.
  - `token_conversion_tests`: all tests passed.
- **Negative control**: changing one golden ID makes `tokenizer_tests` fail with "Golden token ids changed for 01_prose".
- **Golden IDs through the integration inspect tool (CLI)**: identical to both fixtures.
- **`verify_converter_style_preserving.py`, fixtures only (no `--floor20-root`)**
  - 126 fixture checks across 9 modes, 0 failures.
  - IDs equal SentencePiece-Python, with an exact round trip.
  - The 12a71ed converter shows the expected whitespace collapse on 14 fixtures.
- **Inspect CLI, checked manually**
  - These load and run:
    - the adjacent v0002 manifest (normalizer `run3_style_preserving_v1`);
    - the adjacent v0001 manifest (normalizer `english_project_v1`);
    - a model copied away from its manifest, when `--manifest` points to the right manifest.
  - Each of these exits 1:
    - a copied model with no manifest;
    - a `--manifest` path that does not exist;
    - the v0001 model with the v0002 manifest (SHA-256 mismatch);
    - the v0002 model with the v0001 manifest (special_token_count 4 ≠ 512, after `0275239`).
- **Artifact hashes after all work**: 18/18 unchanged. This covers:
  - the v0002 c5a9ebbf directory (6 files);
  - `C:\MINA\tokenizer\manifests\tokenizer` (9 files);
  - the production `C:\MINA\tokenizer\build\Release` tools (3 exes).

## Integration build tool hashes (Release)

- `tokenizer_inspect_tool.exe` `e0bd4250fee4f9d860ceec9912af506ad229d08ccd6f4f9b5a93861532c350ff`
- `tokenizer_convert_tool.exe` `ab7224dfbf522c8487e6c548eb9708ee02a22b89f7d1967ae19d23c6b179dad7`
- `tokenizer_train_tool.exe` `ebdf524ef4293e0daafbfc6425c0f3e7d215f4f137df4f226893b53e60a97c27`
- `tokenizer_parquet_ingest_tool.exe` `d4d97f067bccf1ef868b580ebc9e6843b649a46de0b35338d2b2adbfbf55ee10`

## Limitations

- **v0001 model identity is shape-only.** The v0001 manifest has no model hash, so identity is checked only through `tokenizer_type`, `normalizer_name`, `learned_vocab_size` (32000) and `special_token_count` (4). A different 32000-piece model with 4 specials would still load. The golden test separately pins the committed v0001 model's SHA-256 (`575ffc92…`).
- **The v0002 model is not in the repo.** The golden v0002 test reads from `D:\…\tokenizer-v0002-c5a9ebbf`, or from `MINA_TOKENIZER_V0002_DIR`. It fails closed, rather than skipping, when the model is absent, so `tokenizer_tests` needs that model on any machine that runs it.
- **The committed v0001 `parquet_ingest_progress.json` will not resume.** It has no `normalizer_name`, so it is rejected by design. A new ingest needs `--no-resume`. No ingestion was rerun.
- **Training supports only run3.** A legacy training configuration is refused, not supported.
- **Pre-existing manifests are read by a narrow parser.** `ExtractManifestString` and `ExtractManifestUnsigned` find keys anywhere in the file and reject duplicates. This is not a full JSON parser.
- **Unchanged inspect paths in the docs.** The existing inspect examples in `docs/tokenizer.md` still refer to old `C:\Tokenizer\build\Debug` paths.
- **The inspect tool has no automated tests.** Its `--manifest` behaviour and fail-closed paths were checked manually, as listed above; only the library paths have unit tests.

## Version-specific manifest identity (follow-up)

`ValidateTokenizerManifestIdentity` (SharedTokenizer.h) is now the single rule set used by both
`SharedTokenizer::LoadFromFile` and the converter's `LoadTokenizerIdentity`:

- `tokenizer_version` is required. It must be `tokenizer-v0001` or `tokenizer-v0002-<8 lowercase hex>`. Any other value fails.
- `tokenizer-v0001`: `normalizer_name` must be `english_project_v1`. `model_sha256` is optional, so hash-less manifests still load. A declared hash must be 64 lowercase hex and must match.
- `tokenizer-v0002-*`: `normalizer_name` must be `run3_style_preserving_v1`. `model_sha256` is required, must be 64 lowercase hex, and must match the model bytes.
- The converter previously accepted a v0002 manifest with no hash, or with `"model_sha256": ""`. It also accepted either normalizer with either version. All of these now fail before any output is written.

Tests: `RunSharedTokenizerManifestLoadTest` (extended) and `RunManifestIdentityFailClosedTest` (new, converter) cover:

- a missing hash, an empty hash, a short hash, an uppercase hash, a non-hex hash and an over-long hash;
- a valid but wrong hash;
- the wrong normalizer for each version;
- a missing version and an unknown version;
- the v0001 hash-less and hashed load paths.

A mutation check that set `hashRequired = false` for v0002 made both suites fail.

**MINA-Main compatibility:**

- The manifest-identity change is compatible. `build_floor20_v2_production_split.ps1` and `build_floor20_6p7b_extension.ps1` copy the c5a9ebbf manifest and model verbatim into a shim, and that shim passes the new checks.
- Those scripts are still **incompatible** with this branch's converter for a separate, pre-existing reason. Since 2504761, `token_manifest.json` records `tokenizer_model_hash` as `sha256:d4868cc0…`, but both scripts require `fnv1a64:e62d4d500ba28d7f` and would throw. `TokenizerIdentityGate` and the MINA-Main tests pin the same fnv value. Nothing in MINA-Main was changed.
