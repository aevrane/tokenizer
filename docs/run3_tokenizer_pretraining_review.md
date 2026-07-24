# Run 3 Tokenizer Pre-Training Review

Status: blocked before tokenizer training and before Stage 0 acceptance.

## Approved vocabulary arithmetic

Ryan explicitly approved preserving every named token and every placeholder in
the supplied taxonomy, even though the supplied category arithmetic said 450.
The implementation therefore uses:

- SentencePiece control tokens: 4 (`<unk>`, `<bos>`, `<eos>`, `<pad>`)
- architectural taxonomy tokens: 452
- total special pieces inside the 32,000-piece vocabulary: 456
- remaining non-special SentencePiece piece budget: 31,544

The architectural tokens occupy stable contiguous IDs 4 through 455 in the
category and token order supplied in the Run 3 prompt. Control IDs remain 0
through 3. The actual category counts are:

| Category | Count |
|---|---:|
| Speaker / Role | 16 |
| Self Model Outputs / GAN | 25 |
| Provenance / Reality Status | 35 |
| Epistemic Status | 16 |
| Content / Source Type | 19 |
| Structural / Boundary | 23 |
| Subsystem / Module | 73 |
| Memory Type | 20 |
| Sense Channel | 23 |
| Temporal | 11 |
| Action / Decision | 28 |
| Permission / Authority / Review Gradients | 22 |
| Privacy / Urgency / Confidence | 16 |
| Developmental Stage | 9 |
| Entity Slots | 92 |
| General Reserved Placeholders | 24 |
| Architectural total | 452 |

The Entity Slots count is 92 because the supplied list contains 32 person
slots, 16 organization slots, 16 system slots, 16 entity slots, four unknown
entity tokens, and eight entity placeholders.

## V1 preservation

The active v1 files remain at their existing unversioned operational paths.
Their baseline SHA-256 values are recorded in
`docs/tokenizer-v0001-baseline.sha256`.

V2 artifact writing is restricted to:

`manifests/tokenizer/tokenizer-v0002-{content-hash-prefix}/`

The writer refuses an existing target directory and refuses any artifact whose
identity is not a content-derived `tokenizer-v0002-*` identity. It never
updates the active v1 filenames. Run 2 corpora and checkpoints can therefore
continue using v1 while Run 3 preparation proceeds.

## Document-boundary review

The chosen boundary token is `<|session-end|>`. It is already a named
structural token, so no placeholder is renamed.

The source structures observed on 2026-07-24 are:

- `D:\CorpusShards\shard-*.txt`: one non-empty line is one web record.
- `confessions_tagged.txt`: one confession is exactly two lines: a
  `<|human|>` line followed by one content line.
- dialogue sources, including Kevin: conversations contain multiple tagged
  turns and are separated by blank lines.
- `twain_communication.txt`: letter/communication records have explicit
  `<|Mark-Twain|>` starts.
- `twain_prose.txt`: contains concatenated prose from multiple works but has
  no explicit record tags and no retained chapter/essay sidecar.

The requested definition “one Twain letter/essay/chapter = one document”
cannot yet be implemented truthfully for `twain_prose.txt`. Paragraph
boundaries are present, but treating each paragraph as a chapter would violate
the contract. A source-derived chapter/essay index or the original separated
Twain files is required. No heuristic boundary guess has been implemented.

## Current normalizer audit

The C++ normalizer currently performs these operations in this exact order.

| Operation | What it changes | Content at risk | Can byte fallback recover it? | Recommendation |
|---|---|---|---|---|
| Strip UTF-8 BOM | Removes one leading encoding marker | No intended prose content | No, because it is removed; normally harmless | Keep |
| CRLF and bare CR to LF | Canonicalizes platform line endings | Byte-exact archival fidelity only | No; original line-ending form is lost | Keep, with the transformation declared |
| Tab to ASCII space | Removes tabs and indentation distinctions | Twain indentation and residual technical formatting | No | Remove |
| Curly single quotes to ASCII apostrophes | Replaces `‘` and `’` | Twain typography, contractions, quoted voice; confessional register | No | Remove |
| Curly double quotes to ASCII quotes | Replaces `“` and `”` | Twain dialogue rhythm and typography; confessional quotations | No | Remove |
| En dash to hyphen | Replaces `–` | Punctuation rhythm and ranges | No | Remove |
| Em dash to space-hyphen-space | Replaces `—` and inserts spaces | Strong risk to Twain’s voice and sentence rhythm; also confessions | No | Remove |
| Unicode ellipsis to three periods | Replaces `…` | Emotional pacing and informal register | No | Remove |
| Collapse horizontal whitespace | Replaces repeated whitespace with one ASCII space | Indentation, deliberate spacing, residual technical material | No | Remove |
| Collapse repeated newlines | Replaces paragraph breaks with one newline | Paragraph structure in Twain, Kevin conversations, and dialogue | No | Remove |
| Trim leading/trailing spaces and newlines | Removes boundary whitespace | Indentation and document-level formatting | No | Remove; record parsing should remove separators explicitly |

SentencePiece byte fallback prevents unknown-character failure only for bytes
that reach SentencePiece. It cannot reconstruct punctuation, whitespace, or
line breaks already changed by the C++ normalizer.

### Corpus-specific measured exposure

Counts below are occurrences in the four mandatory source files before
tokenizer normalization.

| Source | Curly single | Curly double | En dash | Em dash | Unicode ellipsis | Repeated spaces | Repeated newlines | Tabs |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Confessions | 16,216 | 2,748 | 123 | 495 | 424 | 0 | 0 | 0 |
| Kevin | 126 | 11 | 1 | 1 | 6 | 0 | 28 | 0 |
| Twain communications | 0 | 2,362 | 0 | 3,480 | 0 | 572 | 3,517 | 0 |
| Twain prose | 22,325 | 41,593 | 0 | 11,982 | 0 | 28,000 | 38,906 | 26 |

The current normalizer would therefore flatten tens of thousands of
style-bearing punctuation and layout events in the mandatory Twain corpus and
thousands in Confessions.

### Approved normalizer decision

Ryan approved `run3_style_preserving_v1` with only:

1. UTF-8 BOM removal.
2. CRLF and bare-CR canonicalization to LF.

Preserve tabs, repeated spaces, repeated newlines, curly quotation marks,
en/em dashes, Unicode ellipses, degree signs, and all other valid UTF-8
characters exactly. Keep SentencePiece’s internal normalizer set to identity,
with whitespace removal disabled and byte fallback enabled.

This recommendation is now activated. Its exact rules are serialized,
SHA-256 hashed, and included in the content-derived v2 identity.

The original Twain source for adding section labels is:

`C:\Sources\SecondBrain\02_Projects\Data-Digestion\Raw-Documents\Mark-Twain.txt`

The Release training wrapper emits `twain_prose_labeled_from_original.txt`
into the prepared Run 3 corpus root with explicit `<|doc-start|>`,
`<|source:mark_twain_prose|>`, and `<|chapter:NNNNN|>` labels when
heading-like source lines are encountered.

## Provenance and byte order

- Acceptance identity uses SHA-256.
- Training manifests include SHA-256 for model, vocabulary, config,
  normalizer rules, canonical token map, and the combined ordered source
  manifest.
- Conversion manifests include SHA-256 for every source and output shard.
- Token IDs are serialized explicitly as little-endian bytes.
- The byte-order unit test confirms token ID `0x1234` serializes as hex
  `34 12`.

## Open gates

1. Validate the prepared combined corpus root before the real run.
2. Only run the real tokenizer training with the Release configuration.
3. After training, complete document-boundary and five-document cross-source
   validation against the `tokenizer-v0002-*` artifact.
4. Stage 0 acceptance remains a separate task and must not begin here.
