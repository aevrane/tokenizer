# Converter whitespace defect: root cause and fix (2026-12-04)

Branch `trained_tokenizer`. Origin: open item §2.3/§8.1 of MINA-Main
`docs/training/report-20261204-security-dataset-audit.md` ("converter whitespace collapse, root cause not identified").

No tokenizer was retrained. No vocabulary or model file changed. No production shard, token binary or manifest was
written. No security dataset was preprocessed. All builds were Release, all runs were CPU only.

## 1. Root cause

`tokenizer_convert_tool.exe` applied the **legacy `english_project_v1` normalizer** to every line, even when the
tokenizer manifest says `run3_style_preserving_v1`.

* On this branch (`origin/trained_tokenizer` @ `3b70a19`), `NormalizeForTokenizer` (`src/tokenizer/SharedTokenizer.cpp:140–215`)
  is the legacy normalizer. It strips a BOM, converts CRLF/CR to LF, converts tab to space, rewrites curly quotes,
  en/em dashes and the ellipsis to ASCII, collapses runs of whitespace, drops trailing spaces, collapses repeated
  newlines, and trims both ends.
* The converter calls it once per `std::getline` line (`TokenConversionPipeline.cpp:1408` in sections mode and
  `:1555` in files mode). It joins the lines with `\n` and never restores the file's final newline. It never reads
  `normalizer_name` from the tokenizer manifest, so the same normalizer runs for every tokenizer.
* Because the normalizer trims each line, all indentation is lost and runs of internal spaces become one space.
  This is exactly the audit's finding: 27,954 ATLAS lines lost their leading spaces, 84 lines had internal runs
  collapsed, and the audit's `re.sub(' +',' ',l).strip(' ')` emulation matched the converter's counts.
* SentencePiece itself is not involved. Both model protos have `normalizer_spec.name=identity` and
  `remove_extra_whitespaces=false`. No vocabulary piece contains `\n`.

The `run3_style_preserving_v1` normalizer (BOM + CRLF/CR only) exists only on the **unpushed** local branch
`codex/run3-tokenizer-v0002` (commit `2504761` onward). There, `NormalizeForTokenizer` was changed in place for every
caller. The production converter binary was never rebuilt from that source (see §2).

## 2. Local source and executable provenance

| Binary (`C:\MINA\tokenizer\build\Release\`) | mtime (local) | SHA-256 | Source it matches |
|---|---|---|---|
| `tokenizer_convert_tool.exe` | 2026-05-19 20:11:57 | `2907ec99ff86a1fcc950c4cdbf1721a89df4d87240bc827b5981f80fc3f0bec2` | **pre-v0002** `trained_tokenizer` line (legacy collapse) |
| `tokenizer_inspect_tool.exe` | 2026-08-09 23:03:48 | `0838232fb979084d5976169722b5c322314c3f4b2f28ece9b6e3b4209874e96f` | local `codex/run3-tokenizer-v0002` (style-preserving) |
| `tokenizer_train_tool.exe` | 2026-08-09 23:03:46 | `4d3e7d690b0cd15b62477416da6ab053a10652e0583b26e74a99b72f795ede25` | local `codex/run3-tokenizer-v0002` |

Evidence for the converter binary:

* It contains the string `fnv1a64:` and no `sha256:`. `MakeChecksum` emits `fnv1a64:` only before commit
  `2504761` ("Prepare Run 3 tokenizer safeguards", 2026-07-24), which switched it to `sha256:`
  (`git log -S fnv1a64`).
* Every converter-produced manifest on disk reports `tokenizer_model_hash = "fnv1a64:e62d4d500ba28d7f"`.
  This holds for the audit cross-check, for `D:\ConvertedTokens\floor20_6p7b_tokens_v0002_c5a9ebbf` and for
  `D:\ConvertedTokens\floor20_6p7b_v2_c5a9ebbf_production`, whose build script hard-codes this exe.
* The exe's mtime is 2026-05-19 20:11, about 18 h **before** `3b70a19` was committed (2026-05-20 13:50).
  It was therefore built from an uncommitted working tree on the `trained_tokenizer` line. The exact source
  snapshot cannot be proven from the hash because MSVC builds are not bit-reproducible.
* Its behaviour matches that source exactly. A Python port of the legacy per-line normalizer reproduces this
  exe's token IDs on all 14 fixtures and all 12 Floor20 prose samples (§4.3). On tokenizer-v0001, the exe's
  output is byte-identical to the fixed converter's legacy path in 52/52 files (§4.4).

The working checkout `C:\MINA\tokenizer` is on `codex/run3-tokenizer-v0002` (`12a71ed`), with 9 commits that are
not on `origin`. `origin/trained_tokenizer` is at `3b70a19`.

### Why inspect and the converter disagreed

`tokenizer_inspect_tool.exe` was built on 2026-08-09 from the local v0002 branch. On that branch
`NormalizeForTokenizer` is BOM + CRLF only, so inspect preserved `"a:\n  name: x"` and agreed with Python.
`tokenizer_convert_tool.exe` is a May build of the legacy source, so it collapsed whitespace. The two tools ran
different source revisions. A converter built from the v0002 branch would also have preserved whitespace, but it
would still have dropped the final newline and stripped a BOM at the start of *every* line. On this branch's
source, a freshly built inspect tool would collapse as well, because `SharedTokenizer::Encode` and the inspect
`normalized:` line still use the legacy normalizer (§6).

## 3. Fix

Commit on `trained_tokenizer` (diff in the appendix). The design rule: **the tokenizer manifest's `normalizer_name`
selects the normalizer, and the legacy path is unchanged.**

* `SharedTokenizer`:
  * Adds `NormalizeStylePreserving`, which strips one leading UTF-8 BOM, maps CRLF/CR to LF and keeps everything else.
  * Adds `IsSupportedNormalizerName`.
  * Adds `NormalizeForTokenizer(input, normalizerName)`, which dispatches by name and throws on an unknown name.
  * Legacy `NormalizeForTokenizer(input)` is **unchanged**. Its other callers (training pipeline, parquet
    ingest, `Encode`, inspect) keep their behaviour.
* `TokenConversionPipeline`:
  * `LoadTokenizerIdentity` reads `normalizer_name` from the tokenizer manifest. It fails closed if the field is
    missing or names an unsupported normalizer.
  * New `NormalizeConverterLine` is used at both former call sites (sections and files modes). For
    `english_project_v1` it calls the legacy normalizer, so behaviour is byte-identical. For
    `run3_style_preserving_v1` it:
    * strips a BOM only on the first line of the file;
    * drops the CR in front of the `\n` delimiter (CRLF);
    * maps any other CR to LF.
  * For style-preserving tokenizers only, a final `\n` is restored when the file ends with one. The result is that
    joining the lines with `\n` gives exactly `NormalizeStylePreserving(whole file)`.
  * `normalizer_name` is recorded in `progress.json`, `token_manifest.json`, the conversion report and
    `TokenConversionResult`.
  * Resume fails closed when the `progress.json` normalizer differs from the manifest normalizer. A `progress.json`
    written by an older converter has no `normalizer_name`, so it is refused, and its collapsed outputs can never be
    mixed with preserved ones.
* Unchanged: tokenizer model, vocabulary, special tokens, the uint16 output format, the `fnv1a64` model-hash
  format, section splitting and file discovery.

## 4. Test results

All runs were Release (`/O2 /Ob2 /DNDEBUG`, MSVC 17 2022, x64) on CPU. SentencePiece is 0.2.1 in both vcpkg C++
and Python.

### 4.1 C++ unit/integration tests

| Binary | Result |
|---|---|
| `token_conversion_tests.exe` (5 existing + 4 new) | **pass** (exit 0, 16 s) |
| `tokenizer_tests.exe` (existing) | **pass** (exit 0) |

`tokenizer_tests.exe` needs `tests/fixtures/tokenizer_repo/exports/`, which `.gitignore` excludes (`exports/`). It
was copied from the main checkout into the worktree. This was a pre-existing gap and has nothing to do with the
change.

New tests in `tests/tokenizer/TokenConversionTests.cpp`:

* `RunStylePreservingNormalizerUnitTest`:
  * only the leading BOM is stripped, and only one; an interior BOM is kept;
  * `\r\n`, `\r` and `\r\r\n` become `\n`;
  * tabs, repeated spaces, blank lines, trailing whitespace and Unicode punctuation are kept;
  * the legacy output for a golden string is frozen;
  * an unknown normalizer throws.
* `RunLegacyNormalizerCompatibilityTest`: tokenizer-v0001 converter IDs equal the historical per-line collapse
  with no final newline.
* `RunStylePreservingRoundTripAllModesTest`: 10 fixtures × 8 modes (files and sections; section counts 1/3/7/20;
  1, 2 and 4 workers) on a tokenizer-v0002 shim. For each, `Decode(ids) == NormalizeStylePreserving(raw)` and
  `ids == EncodeNormalized(NormalizeStylePreserving(raw))` (whole-file encode).
* `RunNormalizerFailClosedTest`: a manifest with an unknown normalizer, a manifest with no normalizer, and a resume
  from a `progress.json` without `normalizer_name` all throw.

### 4.2 Converter vs Python SentencePiece (`scripts/verify_converter_style_preserving.py`)

There are 14 fixture files. 10 are synthetic:

* Python with nested indentation
* tabs
* repeated spaces
* blank lines and trailing whitespace
* Unicode punctuation (curly quotes, en/em dash, ellipsis, NBSP, é, emoji via byte fallback)
* BOM + CRLF + lone CR + `\r\r\n`
* BOM at start only
* no final newline
* final lone CR
* newline-only file
* a 23-line section-boundary file with indented and blank lines at the boundaries

The other 4 are real Python: CPython `textwrap.py` and `argparse.py`, each in LF and CRLF form. Each fixture went
through the **fixed** converter in 9 modes: files mode with 1, 4 or 2 workers or auto, and sections mode with
1/3/7/20 sections and 1 or 4 workers or auto.

| Check | Result |
|---|---|
| converter IDs == `sp.encode(normalize_style_preserving(raw))` (Python, whole file) | **126/126** |
| `sp.decode(converter IDs)` == `normalize_style_preserving(raw)` (exact round-trip) | **126/126** |

The **old** converter (`2907ec99…`) fails both checks on 14/14 fixtures. Its IDs equal the Python legacy-collapse
emulation on 14/14. On `argparse.py` it produced 29,492 tokens where the preserving count is 51,104, so 42% of the
tokens were whitespace that it removed.

### 4.3 Existing prose compatibility (Floor20 scratch samples, tokenizer-v0002)

The prose samples were 12 line-aligned byte slices of about 2 MB each, taken from the head and the middle of shards
000000, 000001, 000050, 000100, 000150 and 000190. They were copied into scratch, about 24.0 MB and 67,581 lines in
total. All were converted in sections mode with 20 sections and auto workers.

| Check | Result |
|---|---|
| fixed converter IDs == Python whole-file encode | 12/12 |
| fixed converter exact round-trip | 12/12 |
| old converter IDs == Python legacy emulation | 12/12 |
| fixed − old token count | **+1 per file** on all 12 (the restored final newline); 5,265,417 vs 5,265,405 |
| fixed IDs minus the final newline == old IDs | 6/12 identical; the other 6 differ only on lines with curly quotes (10 lines) or an ellipsis (1 line) |

Full-shard character census, done to estimate impact on the production corpus:

| Shard | Lines | Curly quotes | En/em dash | Ellipsis | BOM | Tab / repeated space / edge space / CR |
|---|---|---|---|---|---|---|
| 000000 | 618,916 | 167 | 5 | 11 | 2 | 0 / 0 / 0 / 0 |
| 000100 | 367,445 | 67 | 0 | 6 | 1 | 0 / 0 / 0 / 0 |
| 000190 | 450,988 | 116 | 10 | 8 | 0 | 0 / 0 / 0 / 0 |

All three shards end with `\n`.

### 4.4 Legacy tokenizer compatibility (tokenizer-v0001, `english_project_v1`)

The fixed and old converters were compared on all prose samples and all fixtures, in files mode with 2 workers and
in sections mode with auto workers. The output was **byte-identical in 52/52 token files.**

## 5. Corpus compatibility impact

* **The existing Floor20 v0002 production tokens were produced by the old binary.** Their manifests carry
  `fnv1a64:e62d4d500ba28d7f`. They were therefore normalized with `english_project_v1`, while tokenizer-v0002 was
  trained with `run3_style_preserving_v1`. For this cleaned prose the mismatch is small:
  * about 0.03% of lines contain curly quotes, dashes or an ellipsis that were rewritten to ASCII;
  * em dashes became ` - `;
  * a BOM at the start of a line was stripped;
  * each shard file lost its final `\n` token, so documents joined across shard boundaries without a separator.
  * There are no tabs, no repeated spaces, no leading or trailing spaces and no CRs in the shards sampled.
  * **They were not regenerated.** Production shards and manifests are untouched.
* If Floor20 is ever re-converted with the fixed tool, the token streams will differ. There will be +1 token per
  file, and the IDs on lines with curly quotes, dashes or ellipses will change. Training resumed across the old and
  new streams should treat them as different corpora. Converter resume refuses to mix them because of the
  `normalizer_name` check.
* tokenizer-v0001 corpora are unaffected: the outputs are byte-identical.
* **Code and structured data** (AlquistCoder, ATLAS, ATT&CK) must be converted only with the fixed binary.
  `token_manifest.json` must show `"normalizer_name": "run3_style_preserving_v1"`. The audit's
  "converter-equivalent" (collapsed) token counts no longer apply. Use its indent-preserving counts instead.

## 6. Residual risks and limitations

* The production path `C:\MINA\tokenizer\build\Release\tokenizer_convert_tool.exe` is **still the old binary**.
  Nothing was deployed over it. The fixed binary is at `C:\MINA\tokenizer-tt\build-release\Release\` (SHA-256
  below). Pipelines must be pointed at a rebuilt binary on purpose. The way to tell a fixed binary is that
  `token_manifest.json` has a `normalizer_name` field.
* `SharedTokenizer::LoadFromString` still labels every SentencePiece model `english_project_v1`.
  `SharedTokenizer::Encode`, the inspect tool's `normalized:` output, `TokenizerPipeline` and parquet ingest still
  use the legacy normalizer. This branch has no v0002 training code, and changing those paths would alter v0001
  training behaviour. Only the converter is manifest-aware.
* The local branch `codex/run3-tokenizer-v0002` changes `NormalizeForTokenizer` unconditionally, which would break
  v0001 legacy compatibility. Its converter also strips a BOM on every line and drops the final newline. If that
  branch is merged, it should adopt the dispatch introduced here.
* The cross-check uses CPython stdlib files as real code samples, not the security datasets themselves, which were
  not preprocessed as instructed.

## 7. Binary hashes (fixed build, `C:\MINA\tokenizer-tt\build-release\Release\`)

| Binary | SHA-256 |
|---|---|
| `tokenizer_convert_tool.exe` | `94910bd359cbe56cf9453ef650c6c82f96961205ad5ef21f1e8af907aa67513c` |
| `tokenizer_inspect_tool.exe` | `d55ceaed8b4634529f260dd143f9979b6502a797e97d507adba52f70183813a9` |
| `tokenizer_train_tool.exe` | `0d9d266fe058cd35d662070ea61cad1a9904791b9c401d97aa0b1c20a7e2c4a0` |
| `tokenizer_parquet_ingest_tool.exe` | `2224ab40588e285a72f2756ac70be6a64401a1869e8668d51226af0ce46c753f` |
| `token_conversion_tests.exe` | `7fe952d31337595bdb912a7851a899b42ac8520ee1d19b9324ad35e4f5c774ef` |
| `tokenizer_tests.exe` | `eefd693fec983efd1ff54b413ab22dd9e52f6abe04fdff88ab73d26088ee19f6` |

Inputs: tokenizer-v0002 model `d4868cc0d640115853e41f1406e3aa52ecdb45f4d4949f454f761cd695c4d718`;
tokenizer-v0001 model `575ffc927163e80fd4bd2b60e58b320fade0a9972204dddb6e9f5d51067e354b`.

The full machine-readable results are in `docs/evidence/converter-whitespace-20261204/verify_result.json`.

## 8. Exact commands

```powershell
# worktree for the target branch (main checkout stays on codex/run3-tokenizer-v0002)
git -C C:\MINA\tokenizer worktree add ..\tokenizer-tt trained_tokenizer
Set-Location C:\MINA\tokenizer-tt
New-Item -ItemType Junction -Path vcpkg_installed -Target C:\MINA\tokenizer\vcpkg_installed   # reuse installed deps

# Release configure + build (no Debug)
cmake -S . -B build-release -G "Visual Studio 17 2022" -A x64 "-DCMAKE_TOOLCHAIN_FILE=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\vcpkg\scripts\buildsystems\vcpkg.cmake" -DVCPKG_MANIFEST_INSTALL=OFF "-DVCPKG_INSTALLED_DIR=C:\MINA\tokenizer\vcpkg_installed" -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build-release --config Release --parallel

# tests (tokenizer_tests needs the gitignored exports fixture from the main checkout)
Copy-Item -Recurse C:\MINA\tokenizer\tests\fixtures\tokenizer_repo\exports tests\fixtures\tokenizer_repo\exports
$env:PATH = 'C:\MINA\tokenizer\vcpkg_installed\x64-windows\bin;' + $env:PATH
.\build-release\Release\token_conversion_tests.exe
.\build-release\Release\tokenizer_tests.exe
```

```bash
# converter vs Python SentencePiece, old vs new, prose samples, v0001 legacy (scratch only)
S=<scratch dir>
python -P C:/MINA/tokenizer-tt/scripts/verify_converter_style_preserving.py \
  --new-exe C:/MINA/tokenizer-tt/build-release/Release/tokenizer_convert_tool.exe \
  --old-exe C:/MINA/tokenizer/build/Release/tokenizer_convert_tool.exe \
  --v0002-dir D:/TokenizerRun3Output/manifests/tokenizer/tokenizer-v0002-c5a9ebbf \
  --v0001-dir C:/MINA/tokenizer-tt/manifests/tokenizer \
  --vcpkg-bin C:/MINA/tokenizer/vcpkg_installed/x64-windows/bin \
  --scratch "$S/verify" --floor20-root D:/CorpusShardsCleanedFloor20 --result-json "$S/verify_result.json"
# -> fixture checks: 126  prose samples: 12  legacy v0001 files: 52  failures: 0   (3m10s)

# provenance
sha256sum C:/MINA/tokenizer/build/Release/*.exe
grep -c -a "fnv1a64:" C:/MINA/tokenizer/build/Release/tokenizer_convert_tool.exe        # 1
grep -c -a "sha256:"  C:/MINA/tokenizer/build/Release/tokenizer_convert_tool.exe        # 0
git -C C:/MINA/tokenizer log --all --format='%h %ad %s' --date=iso -S'fnv1a64' -- src/tokenizer/TokenConversionPipeline.cpp
grep -o '"tokenizer_model_hash": *"[^"]*"' D:/ConvertedTokens/floor20_6p7b_v2_c5a9ebbf_production/temp_output/token_manifest.json
```

## Appendix: source diff (`include/`, `src/`; tests and script are in the same commit)

```diff
diff --git a/include/tokenizer/SharedTokenizer.h b/include/tokenizer/SharedTokenizer.h
index 88310d1..1d444e9 100644
--- a/include/tokenizer/SharedTokenizer.h
+++ b/include/tokenizer/SharedTokenizer.h
@@ -16,8 +16,22 @@ struct TokenDefinition
     std::string piece;
 };
 
+inline constexpr const char* kLegacyEnglishNormalizerName = "english_project_v1";
+inline constexpr const char* kStylePreservingNormalizerName = "run3_style_preserving_v1";
+
+// Legacy english_project_v1 normalizer (tab/quote/dash/ellipsis rewrites, whitespace collapse, trim).
+// Behaviour is frozen: tokenizer-v0001 corpora and the training pipeline depend on it byte-for-byte.
 std::string NormalizeForTokenizer(const std::string& input);
 
+// run3_style_preserving_v1: strip one leading UTF-8 BOM, CRLF/CR -> LF, everything else unchanged.
+std::string NormalizeStylePreserving(const std::string& input);
+
+[[nodiscard]]
+bool IsSupportedNormalizerName(const std::string& normalizerName);
+
+// Dispatches on the tokenizer manifest's normalizer_name. Throws for unknown names (fail closed).
+std::string NormalizeForTokenizer(const std::string& input, const std::string& normalizerName);
+
 class SharedTokenizer
 {
 public:
diff --git a/include/tokenizer/TokenConversionPipeline.h b/include/tokenizer/TokenConversionPipeline.h
index 8f07d1a..d7de522 100644
--- a/include/tokenizer/TokenConversionPipeline.h
+++ b/include/tokenizer/TokenConversionPipeline.h
@@ -45,6 +45,7 @@ struct TokenConversionResult
     std::string tokenizerId;
     std::string tokenizerVersion;
     std::string tokenizerModelHash;
+    std::string normalizerName;
     std::size_t totalFilesDiscovered = 0;
     std::size_t completedFileCount = 0;
     std::size_t skippedFileCount = 0;
diff --git a/src/tokenizer/SharedTokenizer.cpp b/src/tokenizer/SharedTokenizer.cpp
index c518b2c..4218bc6 100644
--- a/src/tokenizer/SharedTokenizer.cpp
+++ b/src/tokenizer/SharedTokenizer.cpp
@@ -215,6 +215,60 @@ std::string NormalizeForTokenizer(const std::string& input)
     return collapsed.substr(first);
 }
 
+std::string NormalizeStylePreserving(const std::string& input)
+{
+    std::string normalized;
+    normalized.reserve(input.size());
+
+    std::size_t index = 0;
+    if (input.size() >= 3
+        && static_cast<unsigned char>(input[0]) == 0xEF
+        && static_cast<unsigned char>(input[1]) == 0xBB
+        && static_cast<unsigned char>(input[2]) == 0xBF)
+    {
+        index = 3;
+    }
+
+    for (; index < input.size(); ++index)
+    {
+        const char character = input[index];
+        if (character == '\r')
+        {
+            normalized.push_back('\n');
+            if (index + 1 < input.size() && input[index + 1] == '\n')
+            {
+                ++index;
+            }
+            continue;
+        }
+
+        normalized.push_back(character);
+    }
+
+    return normalized;
+}
+
+bool IsSupportedNormalizerName(const std::string& normalizerName)
+{
+    return normalizerName == kLegacyEnglishNormalizerName
+        || normalizerName == kStylePreservingNormalizerName;
+}
+
+std::string NormalizeForTokenizer(const std::string& input, const std::string& normalizerName)
+{
+    if (normalizerName == kLegacyEnglishNormalizerName)
+    {
+        return NormalizeForTokenizer(input);
+    }
+
+    if (normalizerName == kStylePreservingNormalizerName)
+    {
+        return NormalizeStylePreserving(input);
+    }
+
+    throw std::runtime_error("Unsupported tokenizer normalizer: '" + normalizerName + "'");
+}
+
 struct SharedTokenizer::Impl
 {
     sentencepiece::SentencePieceProcessor processor;
diff --git a/src/tokenizer/TokenConversionPipeline.cpp b/src/tokenizer/TokenConversionPipeline.cpp
index 7139244..ee4fd0b 100644
--- a/src/tokenizer/TokenConversionPipeline.cpp
+++ b/src/tokenizer/TokenConversionPipeline.cpp
@@ -66,6 +66,7 @@ struct TokenizerIdentity
     std::string tokenizerId;
     std::string tokenizerVersion;
     std::string tokenizerModelHash;
+    std::string normalizerName;
     std::filesystem::path modelPath;
     std::filesystem::path manifestPath;
 };
@@ -83,6 +84,7 @@ struct ProgressState
     std::string tokenizerId;
     std::string tokenizerVersion;
     std::string tokenizerModelHash;
+    std::string normalizerName;
     std::string inputRoot;
     std::string outputRoot;
     std::string orderedFilesPath;
@@ -570,11 +572,20 @@ TokenizerIdentity LoadTokenizerIdentity(const std::filesystem::path& tokenizerRo
     identity.tokenizerId = ExtractJsonString(manifestText, "tokenizer_id");
     identity.tokenizerVersion = ExtractJsonString(manifestText, "tokenizer_version");
     identity.tokenizerModelHash = MakeChecksum(ReadFile(identity.modelPath));
+    identity.normalizerName = ExtractJsonString(manifestText, "normalizer_name");
 
     if (identity.tokenizerId.empty() || identity.tokenizerVersion.empty())
     {
         throw std::runtime_error("Shared tokenizer manifest is missing tokenizer_id or tokenizer_version.");
     }
+    if (identity.normalizerName.empty())
+    {
+        throw std::runtime_error("Shared tokenizer manifest is missing normalizer_name: " + identity.manifestPath.string());
+    }
+    if (!IsSupportedNormalizerName(identity.normalizerName))
+    {
+        throw std::runtime_error("Shared tokenizer manifest declares an unsupported normalizer_name: " + identity.normalizerName);
+    }
 
     return identity;
 }
@@ -725,6 +736,7 @@ std::string BuildProgressJson(const ProgressState& progress)
     stream << "  \"tokenizer_id\": " << QuoteJson(progress.tokenizerId) << ",\n";
     stream << "  \"tokenizer_version\": " << QuoteJson(progress.tokenizerVersion) << ",\n";
     stream << "  \"tokenizer_model_hash\": " << QuoteJson(progress.tokenizerModelHash) << ",\n";
+    stream << "  \"normalizer_name\": " << QuoteJson(progress.normalizerName) << ",\n";
     stream << "  \"input_root\": " << QuoteJson(progress.inputRoot) << ",\n";
     stream << "  \"output_root\": " << QuoteJson(progress.outputRoot) << ",\n";
     stream << "  \"ordered_files_path\": " << QuoteJson(progress.orderedFilesPath) << ",\n";
@@ -762,6 +774,7 @@ ProgressState ParseProgressJson(const std::string& json)
     progress.tokenizerId = ExtractJsonString(json, "tokenizer_id");
     progress.tokenizerVersion = ExtractJsonString(json, "tokenizer_version");
     progress.tokenizerModelHash = ExtractJsonString(json, "tokenizer_model_hash");
+    progress.normalizerName = ExtractJsonString(json, "normalizer_name");
     progress.inputRoot = ExtractJsonString(json, "input_root");
     progress.outputRoot = ExtractJsonString(json, "output_root");
     progress.orderedFilesPath = ExtractJsonString(json, "ordered_files_path");
@@ -900,6 +913,7 @@ std::string BuildManifestJson(
     stream << "  \"tokenizer_id\": " << QuoteJson(identity.tokenizerId) << ",\n";
     stream << "  \"tokenizer_version\": " << QuoteJson(identity.tokenizerVersion) << ",\n";
     stream << "  \"tokenizer_model_hash\": " << QuoteJson(identity.tokenizerModelHash) << ",\n";
+    stream << "  \"normalizer_name\": " << QuoteJson(identity.normalizerName) << ",\n";
     stream << "  \"token_id_type\": \"uint16_le\",\n";
     stream << "  \"input_root\": " << QuoteJson(config.inputRoot.string()) << ",\n";
     stream << "  \"output_root\": " << QuoteJson(config.outputRoot.string()) << ",\n";
@@ -992,6 +1006,7 @@ std::string BuildReportMarkdown(
     stream << "- tokenizer identifier: `" << identity.tokenizerId << "`\n";
     stream << "- tokenizer version: `" << identity.tokenizerVersion << "`\n";
     stream << "- tokenizer model hash: `" << identity.tokenizerModelHash << "`\n";
+    stream << "- normalizer: `" << identity.normalizerName << "`\n";
     stream << "- input root: `" << config.inputRoot.string() << "`\n";
     stream << "- output root: `" << config.outputRoot.string() << "`\n";
     stream << "- total source files discovered: `" << discovered.size() << "`\n";
@@ -1348,6 +1363,58 @@ void CleanupPartialOutputsForFile(const TokenConversionConfig& config, const std
     RemoveIfExists(OutputPathForRelativeInput(config, relativeInputPath));
 }
 
+// Normalizes one line produced by std::getline for the converter.
+// english_project_v1: the frozen legacy per-line normalizer (unchanged behaviour).
+// run3_style_preserving_v1: joining the returned lines with '\n', plus a final '\n' when the file ends
+// with one (see AppendFinalNewlineIfRequired), reproduces NormalizeStylePreserving(whole file) exactly:
+// only a BOM at the very start of the file is removed, a CR before the LF delimiter is dropped (CRLF), and
+// any other CR becomes LF. Indentation, tabs, repeated spaces, blank lines and trailing whitespace survive.
+std::string NormalizeConverterLine(
+    const std::string& normalizerName,
+    const std::string& rawLine,
+    const bool isFirstLineOfFile,
+    const bool terminatedByNewline)
+{
+    if (normalizerName != kStylePreservingNormalizerName)
+    {
+        return NormalizeForTokenizer(rawLine, normalizerName);
+    }
+
+    std::size_t begin = 0;
+    if (isFirstLineOfFile
+        && rawLine.size() >= 3
+        && static_cast<unsigned char>(rawLine[0]) == 0xEF
+        && static_cast<unsigned char>(rawLine[1]) == 0xBB
+        && static_cast<unsigned char>(rawLine[2]) == 0xBF)
+    {
+        begin = 3;
+    }
+
+    std::size_t end = rawLine.size();
+    if (terminatedByNewline && end > begin && rawLine[end - 1] == '\r')
+    {
+        --end;
+    }
+
+    std::string normalized = rawLine.substr(begin, end - begin);
+    for (char& character : normalized)
+    {
+        if (character == '\r')
+        {
+            character = '\n';
+        }
+    }
+
+    return normalized;
+}
+
+// The legacy normalizer trims trailing newlines, so the final newline is only restored for
+// style-preserving tokenizers; legacy output stays byte-identical to earlier converter builds.
+bool ShouldAppendFinalNewline(const std::string& normalizerName, const bool lastLineTerminatedByNewline)
+{
+    return normalizerName == kStylePreservingNormalizerName && lastLineTerminatedByNewline;
+}
+
 std::size_t CountFileLines(const std::filesystem::path& path)
 {
     std::ifstream stream(path, std::ios::binary);
@@ -1373,6 +1440,7 @@ std::size_t CountFileLines(const std::filesystem::path& path)
 
 SectionReadResult ReadFileSections(
     const TokenConversionConfig& config,
+    const std::string& normalizerName,
     const DiscoveredFile& discoveredFile,
     RunState& runState,
     const std::function<void(const RunState&, bool)>& publishProgress)
@@ -1402,10 +1470,14 @@ SectionReadResult ReadFileSections(
     std::uint64_t nextDurableCheckpoint = checkpointBytes;
     Clock::time_point lastHeartbeat = Clock::now();
 
+    bool lastLineTerminatedByNewline = false;
     while (std::getline(inputStream, rawLine))
     {
+        const bool isFirstLine = runState.currentFileLinesProcessed == 0;
+        lastLineTerminatedByNewline = !inputStream.eof();
         ++runState.currentFileLinesProcessed;
-        const std::string normalizedLine = NormalizeForTokenizer(rawLine);
+        const std::string normalizedLine =
+            NormalizeConverterLine(normalizerName, rawLine, isFirstLine, lastLineTerminatedByNewline);
         if (!lineStartOffsets.empty())
         {
             normalizedText.push_back('\n');
@@ -1444,6 +1516,11 @@ SectionReadResult ReadFileSections(
         throw std::runtime_error("Failed while reading input file: " + discoveredFile.relativePath);
     }
 
+    if (!lineStartOffsets.empty() && ShouldAppendFinalNewline(normalizerName, lastLineTerminatedByNewline))
+    {
+        normalizedText.push_back('\n');
+    }
+
     SectionReadResult result;
     result.normalizedText = std::move(normalizedText);
     result.lineStartOffsets = std::move(lineStartOffsets);
@@ -1506,6 +1583,7 @@ std::optional<int> FindUnknownTokenId(const SharedTokenizer& tokenizer)
 
 FileOutput ConvertSingleFileSequential(
     const TokenConversionConfig& config,
+    const std::string& normalizerName,
     const SharedTokenizer& tokenizer,
     const std::optional<int> unknownTokenId,
     const DiscoveredFile& discoveredFile,
@@ -1552,14 +1630,17 @@ FileOutput ConvertSingleFileSequential(
 
         while (std::getline(inputStream, rawLine))
         {
-            const std::string normalizedLine = NormalizeForTokenizer(rawLine);
+            const bool isFirstLine = runState.currentFileLinesProcessed == 0;
+            const bool terminatedByNewline = !inputStream.eof();
+            const std::string normalizedLine =
+                NormalizeConverterLine(normalizerName, rawLine, isFirstLine, terminatedByNewline);
             sectionText.append(normalizedLine);
 
             ++runState.currentFileLinesProcessed;
             ++linesInCurrentSection;
 
             const bool moreLinesRemain = runState.currentFileLinesProcessed < totalLines;
-            if (moreLinesRemain)
+            if (moreLinesRemain || ShouldAppendFinalNewline(normalizerName, terminatedByNewline))
             {
                 sectionText.push_back('\n');
             }
@@ -1656,6 +1737,7 @@ FileOutput ConvertSingleFileSequential(
 
 FileOutput ConvertSingleFileParallelSections(
     const TokenConversionConfig& config,
+    const std::string& normalizerName,
     const std::filesystem::path& tokenizerModelPath,
     const std::optional<int> unknownTokenId,
     const DiscoveredFile& discoveredFile,
@@ -1668,7 +1750,7 @@ FileOutput ConvertSingleFileParallelSections(
     std::filesystem::create_directories(finalPath.parent_path());
 
     const SectionReadResult readResult =
-        ReadFileSections(config, discoveredFile, runState, publishProgress);
+        ReadFileSections(config, normalizerName, discoveredFile, runState, publishProgress);
     const std::size_t sectionCount = readResult.sectionCount;
     const std::string& normalizedText = readResult.normalizedText;
     const std::vector<SectionBuffer>& sections = readResult.sections;
@@ -1865,6 +1947,7 @@ TokenConversionResult TokenConversionPipeline::Run(const TokenConversionConfig&
     progress.tokenizerId = identity.tokenizerId;
     progress.tokenizerVersion = identity.tokenizerVersion;
     progress.tokenizerModelHash = identity.tokenizerModelHash;
+    progress.normalizerName = identity.normalizerName;
     progress.inputRoot = config.inputRoot.string();
     progress.outputRoot = config.outputRoot.string();
     progress.orderedFilesPath = OrderedFilesPath(config).string();
@@ -1885,6 +1968,15 @@ TokenConversionResult TokenConversionPipeline::Run(const TokenConversionConfig&
         {
             throw std::runtime_error("Progress file tokenizer metadata does not match the currently configured shared tokenizer.");
         }
+        if (progress.normalizerName != identity.normalizerName)
+        {
+            // Progress files written before normalizer_name was recorded came from converter builds that always
+            // applied the legacy whitespace-collapsing normalizer; never mix those outputs with a different one.
+            throw std::runtime_error(
+                "Progress file normalizer_name ('" + progress.normalizerName
+                + "') does not match the shared tokenizer normalizer ('" + identity.normalizerName
+                + "'); rerun with --no-resume into a fresh output root.");
+        }
         if (progress.inputRoot != config.inputRoot.string() || progress.outputRoot != config.outputRoot.string())
         {
             throw std::runtime_error("Progress file roots do not match the current converter configuration.");
@@ -2050,6 +2142,7 @@ TokenConversionResult TokenConversionPipeline::Run(const TokenConversionConfig&
             {
                 const FileOutput output = ConvertSingleFileParallelSections(
                     config,
+                    identity.normalizerName,
                     identity.modelPath,
                     unknownTokenId,
                     file,
@@ -2212,6 +2305,7 @@ TokenConversionResult TokenConversionPipeline::Run(const TokenConversionConfig&
         result.tokenizerId = identity.tokenizerId;
         result.tokenizerVersion = identity.tokenizerVersion;
         result.tokenizerModelHash = identity.tokenizerModelHash;
+        result.normalizerName = identity.normalizerName;
         result.totalFilesDiscovered = discovered.size();
         result.completedFileCount = progress.completedFileCount;
         result.skippedFileCount = progress.skippedFileCount;
@@ -2292,6 +2386,7 @@ TokenConversionResult TokenConversionPipeline::Run(const TokenConversionConfig&
                 {
                     const FileOutput output = ConvertSingleFileSequential(
                         config,
+                        identity.normalizerName,
                         workerTokenizer,
                         workerUnknownTokenId,
                         file,
@@ -2451,6 +2546,7 @@ TokenConversionResult TokenConversionPipeline::Run(const TokenConversionConfig&
     result.tokenizerId = identity.tokenizerId;
     result.tokenizerVersion = identity.tokenizerVersion;
     result.tokenizerModelHash = identity.tokenizerModelHash;
+    result.normalizerName = identity.normalizerName;
     result.totalFilesDiscovered = discovered.size();
     result.completedFileCount = progress.completedFileCount;
     result.skippedFileCount = progress.skippedFileCount;
```
