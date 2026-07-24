# Run 3 Twain label correction for tokenizer v0002

Date: 2026-07-24

## Source edits before retraining

Prepared corpus root: `D:\TokenizerRun3PreparedCorpus`

| File | `<|doc-start|>` replaced | `<|source:mark_twain_prose|>` removed | Other boundary fixes | Remaining forbidden labels |
| --- | ---: | ---: | --- | ---: |
| `phase3_forced/twain_prose.txt` | 0 | 0 | unchanged; no provenance tag was added to plain prose | 0 |
| `phase3_forced/twain_prose_labeled_from_original.txt` | 3,579 | 3,579 | inserted 3,578 inter-document `<eos>` lines and converted final `<|doc-end|>` to `<eos>` | 0 |
| `phase3_forced/twain_communication.txt` | 0 | 0 | wrapped 522 existing `<|Mark-Twain|>` starts as `<bos> <|Mark-Twain|>` and added 522 `<eos>` boundaries | 0 |

Corrected Twain document boundary:

```text
<bos> <|Mark-Twain|>
[document text]
<eos>
```

Full prepared-corpus scan:

```text
rg -n '<\|doc-start\|>|<\|source:[^>]+\|>' D:\TokenizerRun3PreparedCorpus
FORBIDDEN_LABEL_SCAN=clean
```

## Corrected v0002 artifact

Output artifact:

```text
D:\TokenizerRun3Output\manifests\tokenizer\tokenizer-v0002-dc31e148
```

Version/hash:

```text
tokenizer-v0002-dc31e148
version_derivation_sha256=dc31e1480c12d2a8234b795f27d387a1c64e53cbd170001db7ce0e7779bfd7c2
```

Artifact hashes:

```text
model_sha256=9df88ad92e3d6364a71623a8970a3a2732c403a7e0f5511e138e28c1425a0440
vocabulary_sha256=a6ae7d971fe6790a800c666cb0d3d33ff32f7eb155c6e374aa27eeb9f34573ff
config_sha256=2c9ef214d4e357d8d58ffaeee2dbfae8268e6b64ba10608ea6168427a5cca2c6
normalizer_sha256=e4324725a2bea4a68758f7a480a7076725698c04b4b86b83228d6abb3a7d7dc3
canonical_token_map_sha256=a45a5e2ad6711bebca8cfd5fb826c87907c22aa88386e3160987eac102e29d3e
combined_source_manifest_sha256=b61efbc3299e6cd33c2394dffe5041b4e540158b2e0bb44617e1919277d39eca
```

## Validation

Manifest and token map checks:

| Check | Result |
| --- | --- |
| Requested vocabulary | 32,000 |
| Learned vocabulary | 32,000 |
| Special tokens | 456 |
| Architectural special tokens | 452 |
| Learned pieces budget | 31,544 |
| Special token ID range | 0-455 |
| Distinct special token IDs | 456 |
| `<unk>` | ID 0 |
| `<bos>` | ID 1 |
| `<eos>` | ID 2 |
| `<pad>` | ID 3 |
| `<|Mark-Twain|>` | ID 7 |
| Normalizer | `run3_style_preserving_v1` |
| Training text count | 5,001,345 |
| Scanned training text count | 395,499,579 |
| Guaranteed training text count | 446,384 |
| Held-out text count | 10 |

Mandatory source inclusion from the manifest:

| Source | Included | Kind | Records | Texts |
| --- | --- | --- | ---: | ---: |
| `phase3_forced/confessions_tagged.txt` | true | `supplemental_corpus_text` | 52,244 | 52,244 |
| `phase3_forced/kevin_deegan_clean.txt` | true | `supplemental_corpus_text` | 784 | 756 |
| `phase3_forced/twain_communication.txt` | true | `supplemental_corpus_text` | 14,185 | 10,668 |
| `phase3_forced/twain_prose.txt` | true | `supplemental_corpus_text` | 206,203 | 167,297 |
| `phase3_forced/twain_prose_labeled_from_original.txt` | true | `supplemental_corpus_text` | 283,616 | 215,419 |

Round-trip inspection on Twain samples passed: normalized text matched decoded text for three Twain-style samples, including one corrected `<bos> <|Mark-Twain|>` boundary sample.

Note: `<bos>` and `<eos>` are SentencePiece control pieces with fixed IDs 1 and 2. The plain text encode path round-trips literal `<bos>` and `<eos>` text, while control IDs are available for caller-side injection.

## v0001 preservation

The v0001 files in `C:\MINA\tokenizer\manifests\tokenizer` retained the previously recorded SHA-256 values:

```text
575FFC927163E80FD4BD2B60E58B320FADE0A9972204DDDB6E9F5D51067E354B  shared_tokenizer.model
0E0FDF94D2AC6C5753CFE6E9691DF382E6B631999816E93C2430E951D4F3C6F6  shared_tokenizer.vocab.tsv
38712BFAC86C48FD83D7BC74C578385BB136F3C0E637A20C876BB45C249E0E0E  shared_tokenizer.config.json
000C9B009BCE42469D1AC684FC67AF15C8BD7823CEAEE6249B8747CEDF3D0809  shared_tokenizer.manifest.json
```

## Run 3 decision

Yes. `tokenizer-v0002-dc31e148` is the corrected tokenizer v0002 for Run 3.
