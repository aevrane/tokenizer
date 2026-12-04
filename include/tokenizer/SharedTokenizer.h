#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Mina::Tokenizer
{
struct TokenDefinition
{
    int id = -1;
    bool special = false;
    std::string label;
    std::string piece;
};

inline constexpr const char* kLegacyEnglishNormalizerName = "english_project_v1";
inline constexpr const char* kStylePreservingNormalizerName = "run3_style_preserving_v1";

// Legacy english_project_v1 normalizer (tab/quote/dash/ellipsis rewrites, whitespace collapse, trim).
// Behaviour is frozen byte-for-byte (body identical to trained_tokenizer 3b70a19): tokenizer-v0001 models,
// tokenizer-v0001 corpora and parquet ingestion depend on it. New code should call the two-argument
// dispatcher with an explicit normalizer name instead.
std::string NormalizeForTokenizer(const std::string& input);

// run3_style_preserving_v1: strip one leading UTF-8 BOM, CRLF/CR -> LF, everything else unchanged.
std::string NormalizeStylePreserving(const std::string& input);

[[nodiscard]]
bool IsSupportedNormalizerName(const std::string& normalizerName);

// Dispatches on the tokenizer manifest's normalizer_name. Throws for unknown names (fail closed).
std::string NormalizeForTokenizer(const std::string& input, const std::string& normalizerName);

inline constexpr const char* kTokenizerV0001Version = "tokenizer-v0001";
inline constexpr const char* kTokenizerV0002VersionPrefix = "tokenizer-v0002-";

struct TokenizerManifestIdentity
{
    std::string tokenizerVersion;
    std::string normalizerName;
    // Empty only for a hash-less tokenizer-v0001 manifest.
    std::string declaredModelSha256;
};

// Version-specific manifest identity rules, shared by SharedTokenizer::LoadFromFile and the token converter:
//   tokenizer_version is required: "tokenizer-v0001" or "tokenizer-v0002-<8 lowercase hex>"; anything else fails.
//   tokenizer-v0001: normalizer_name must be english_project_v1; model_sha256 is optional (hash-less manifests
//     stay loadable) but, when declared, must be 64 lowercase hex and match.
//   tokenizer-v0002-*: normalizer_name must be run3_style_preserving_v1; model_sha256 is required, must be
//     64 lowercase hex, and must equal actualModelSha256.
// actualModelSha256 is the lowercase hex SHA-256 of the model bytes. Throws std::runtime_error on any violation.
[[nodiscard]]
TokenizerManifestIdentity ValidateTokenizerManifestIdentity(
    const std::string& manifestText,
    const std::string& actualModelSha256,
    const std::filesystem::path& manifestPath);

class SharedTokenizer
{
public:
    SharedTokenizer() = default;
    SharedTokenizer(
        const std::string& serializedModel,
        const std::vector<TokenDefinition>& tokens,
        const std::map<std::string, int>& specialTokenIds,
        const std::string& tokenizerType,
        const std::string& normalizerName);

public:
    // Loads modelPath and takes normalizer_name from shared_tokenizer.manifest.json in the same directory.
    // Fails closed when the manifest is missing, violates ValidateTokenizerManifestIdentity (version,
    // version-specific normalizer, model_sha256), or its tokenizer_type / vocabulary shape does not match.
    [[nodiscard]]
    static SharedTokenizer LoadFromFile(const std::filesystem::path& modelPath);

    // Same checks as LoadFromFile(modelPath) with an explicit manifest location, for models stored away
    // from their manifest.
    [[nodiscard]]
    static SharedTokenizer LoadFromFile(
        const std::filesystem::path& modelPath,
        const std::filesystem::path& manifestPath);

    // Serialized SentencePiece loads carry no manifest, so the caller must name the normalizer explicitly.
    // Throws for unsupported normalizer names.
    [[nodiscard]]
    static SharedTokenizer LoadFromString(const std::string& serializedModel, const std::string& normalizerName);

    // Applies this tokenizer's own normalizer (GetNormalizerName()) before encoding.
    [[nodiscard]]
    std::vector<int> Encode(const std::string& input) const;

    [[nodiscard]]
    std::vector<int> EncodeNormalized(const std::string& normalizedInput) const;

    [[nodiscard]]
    std::string Decode(const std::vector<int>& tokenIds) const;

    [[nodiscard]]
    std::vector<std::string> DescribeTokens(const std::vector<int>& tokenIds) const;

    [[nodiscard]]
    std::size_t GetVocabSize() const noexcept;

    [[nodiscard]]
    const std::vector<TokenDefinition>& GetTokens() const noexcept;

    [[nodiscard]]
    const std::map<std::string, int>& GetSpecialTokenIds() const noexcept;

    [[nodiscard]]
    const std::string& GetTokenizerType() const noexcept;

    [[nodiscard]]
    const std::string& GetNormalizerName() const noexcept;

    [[nodiscard]]
    std::string SerializeModel() const;

    [[nodiscard]]
    std::string SerializeVocab() const;

private:
    struct Impl;

    [[nodiscard]]
    static SharedTokenizer LoadLegacyTextModel(const std::string& serializedModel);

private:
    [[nodiscard]]
    static std::string EncodeHex(const std::string& value);

    [[nodiscard]]
    static std::string DecodeHex(const std::string& value);

    [[nodiscard]]
    static std::string EscapeVisible(const std::string& value);

private:
    std::vector<TokenDefinition> tokens;
    std::map<std::string, int> specialTokenIds;
    std::string serializedModel;
    std::string tokenizerType = "byte_bpe_v1";
    std::string normalizerName = "english_project_v1";
    std::shared_ptr<Impl> impl;
};
}
