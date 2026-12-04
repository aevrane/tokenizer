#include "tokenizer/SharedTokenizer.h"

#include <cctype>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "sentencepiece_processor.h"
#include "tokenizer/StrongHash.h"

namespace Mina::Tokenizer
{
namespace
{
std::string ReplaceAll(std::string value, const std::string& needle, const std::string& replacement)
{
    std::size_t position = value.find(needle);
    while (position != std::string::npos)
    {
        value.replace(position, needle.size(), replacement);
        position = value.find(needle, position + replacement.size());
    }

    return value;
}

std::string NormalizeVisibleWhitespaceMarkers(std::string value)
{
    value = ReplaceAll(value, "\xE2\x96\x81", "[ws]");

    // Common mojibake forms for the SentencePiece whitespace marker when UTF-8
    // bytes are interpreted through a Windows codepage path before being shown.
    value = ReplaceAll(value, "\xC3\xA2\xE2\x80\x93\xC2\x81", "[ws]");
    value = ReplaceAll(value, "\xC3\xA2\xE2\x80\x93", "[ws]");

    return value;
}

std::vector<std::string> SplitTabLine(const std::string& line)
{
    std::vector<std::string> fields;
    std::string current;

    for (char character : line)
    {
        if (character == '\t')
        {
            fields.push_back(current);
            current.clear();
            continue;
        }

        current.push_back(character);
    }

    fields.push_back(current);
    return fields;
}

int HexValue(char character)
{
    if (character >= '0' && character <= '9')
    {
        return character - '0';
    }

    if (character >= 'a' && character <= 'f')
    {
        return 10 + (character - 'a');
    }

    if (character >= 'A' && character <= 'F')
    {
        return 10 + (character - 'A');
    }

    throw std::runtime_error("Invalid hex digit in tokenizer model.");
}

std::string ReadBinaryFile(const std::filesystem::path& path, const std::string& description)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open())
    {
        throw std::runtime_error("Unable to open " + description + ": " + path.string());
    }

    std::ostringstream buffer;
    buffer << stream.rdbuf();
    if (!stream.good() && !stream.eof())
    {
        throw std::runtime_error("Unable to read " + description + ": " + path.string());
    }
    return buffer.str();
}

// Reads a top-level-style `"key": "value"` pair from a tokenizer manifest. Returns nullopt when the key is
// absent. Fails closed when the key occurs more than once (ambiguous) or its value is not a plain JSON string
// without escapes (normalizer names, tokenizer types and hex hashes never need escaping).
std::optional<std::string> ExtractManifestString(
    const std::string& json,
    const std::string& key,
    const std::filesystem::path& manifestPath)
{
    const std::string quotedKey = "\"" + key + "\"";
    const std::size_t keyPosition = json.find(quotedKey);
    if (keyPosition == std::string::npos)
    {
        return std::nullopt;
    }
    if (json.find(quotedKey, keyPosition + quotedKey.size()) != std::string::npos)
    {
        throw std::runtime_error(
            "Shared tokenizer manifest declares \"" + key + "\" more than once: " + manifestPath.string());
    }

    std::size_t position = keyPosition + quotedKey.size();
    const auto skipWhitespace = [&]()
    {
        while (position < json.size()
            && (json[position] == ' ' || json[position] == '\t' || json[position] == '\n' || json[position] == '\r'))
        {
            ++position;
        }
    };

    skipWhitespace();
    if (position >= json.size() || json[position] != ':')
    {
        throw std::runtime_error("Malformed \"" + key + "\" entry in tokenizer manifest: " + manifestPath.string());
    }
    ++position;
    skipWhitespace();
    if (position >= json.size() || json[position] != '"')
    {
        throw std::runtime_error(
            "Tokenizer manifest \"" + key + "\" must be a JSON string: " + manifestPath.string());
    }
    ++position;

    const std::size_t end = json.find('"', position);
    if (end == std::string::npos)
    {
        throw std::runtime_error("Unterminated \"" + key + "\" value in tokenizer manifest: " + manifestPath.string());
    }
    const std::string value = json.substr(position, end - position);
    if (value.find('\\') != std::string::npos || value.find('\n') != std::string::npos)
    {
        throw std::runtime_error(
            "Tokenizer manifest \"" + key + "\" contains an escape or newline: " + manifestPath.string());
    }
    return value;
}

// Same strictness as ExtractManifestString for a non-negative JSON integer value.
std::optional<std::size_t> ExtractManifestUnsigned(
    const std::string& json,
    const std::string& key,
    const std::filesystem::path& manifestPath)
{
    const std::string quotedKey = "\"" + key + "\"";
    const std::size_t keyPosition = json.find(quotedKey);
    if (keyPosition == std::string::npos)
    {
        return std::nullopt;
    }
    if (json.find(quotedKey, keyPosition + quotedKey.size()) != std::string::npos)
    {
        throw std::runtime_error(
            "Shared tokenizer manifest declares \"" + key + "\" more than once: " + manifestPath.string());
    }

    std::size_t position = keyPosition + quotedKey.size();
    while (position < json.size() && (json[position] == ' ' || json[position] == '\t'))
    {
        ++position;
    }
    if (position >= json.size() || json[position] != ':')
    {
        throw std::runtime_error("Malformed \"" + key + "\" entry in tokenizer manifest: " + manifestPath.string());
    }
    ++position;
    while (position < json.size() && (json[position] == ' ' || json[position] == '\t'))
    {
        ++position;
    }
    const std::size_t start = position;
    while (position < json.size() && json[position] >= '0' && json[position] <= '9')
    {
        ++position;
    }
    if (position == start || position - start > 9)
    {
        throw std::runtime_error(
            "Tokenizer manifest \"" + key + "\" must be a small non-negative integer: " + manifestPath.string());
    }
    return static_cast<std::size_t>(std::stoul(json.substr(start, position - start)));
}

void CheckSentencePieceStatus(const sentencepiece::util::Status& status, const std::string& context)
{
    if (!status.ok())
    {
        throw std::runtime_error(context + ": " + status.ToString());
    }
}

std::map<std::string, int> BuildSpecialTokenIds(const sentencepiece::SentencePieceProcessor& processor)
{
    std::map<std::string, int> specialTokenIds;

    if (processor.pad_id() >= 0)
    {
        specialTokenIds["<pad>"] = processor.pad_id();
    }

    if (processor.bos_id() >= 0)
    {
        specialTokenIds["<bos>"] = processor.bos_id();
    }

    if (processor.eos_id() >= 0)
    {
        specialTokenIds["<eos>"] = processor.eos_id();
    }

    if (processor.unk_id() >= 0)
    {
        specialTokenIds["<unk>"] = processor.unk_id();
    }

    for (int id = 0; id < processor.GetPieceSize(); ++id)
    {
        const std::string piece = processor.IdToPiece(id);
        if (piece.size() >= 4 && piece.rfind("<|", 0) == 0
            && piece.compare(piece.size() - 2, 2, "|>") == 0)
        {
            specialTokenIds[piece] = id;
        }
    }

    return specialTokenIds;
}

std::vector<TokenDefinition> BuildTokenDefinitions(const sentencepiece::SentencePieceProcessor& processor)
{
    std::vector<TokenDefinition> tokens;
    tokens.reserve(static_cast<std::size_t>(processor.GetPieceSize()));

    for (int id = 0; id < processor.GetPieceSize(); ++id)
    {
        TokenDefinition token;
        token.id = id;
        token.piece = processor.IdToPiece(id);
        token.special =
            processor.IsControl(id) || processor.IsUnknown(id)
            || id == processor.pad_id() || id == processor.bos_id() || id == processor.eos_id()
            || (token.piece.size() >= 4 && token.piece.rfind("<|", 0) == 0
                && token.piece.compare(token.piece.size() - 2, 2, "|>") == 0);
        token.label = token.special ? token.piece : ("piece_" + std::to_string(id));
        if (token.special)
        {
            token.piece.clear();
        }
        tokens.push_back(std::move(token));
    }

    return tokens;
}
}

std::string NormalizeForTokenizer(const std::string& input)
{
    std::string normalized = input;

    if (normalized.size() >= 3
        && static_cast<unsigned char>(normalized[0]) == 0xEF
        && static_cast<unsigned char>(normalized[1]) == 0xBB
        && static_cast<unsigned char>(normalized[2]) == 0xBF)
    {
        normalized = normalized.substr(3);
    }

    normalized = ReplaceAll(normalized, "\r\n", "\n");
    normalized = ReplaceAll(normalized, "\r", "\n");
    normalized = ReplaceAll(normalized, "\t", " ");
    normalized = ReplaceAll(normalized, "\xE2\x80\x98", "'");
    normalized = ReplaceAll(normalized, "\xE2\x80\x99", "'");
    normalized = ReplaceAll(normalized, "\xE2\x80\x9C", "\"");
    normalized = ReplaceAll(normalized, "\xE2\x80\x9D", "\"");
    normalized = ReplaceAll(normalized, "\xE2\x80\x93", "-");
    normalized = ReplaceAll(normalized, "\xE2\x80\x94", " - ");
    normalized = ReplaceAll(normalized, "\xE2\x80\xA6", "...");

    std::string collapsed;
    collapsed.reserve(normalized.size());

    bool previousSpace = false;
    bool previousNewline = false;

    for (char character : normalized)
    {
        if (character == '\n')
        {
            while (!collapsed.empty() && collapsed.back() == ' ')
            {
                collapsed.pop_back();
            }

            if (!previousNewline)
            {
                collapsed.push_back('\n');
            }

            previousSpace = false;
            previousNewline = true;
            continue;
        }

        if (std::isspace(static_cast<unsigned char>(character)) != 0)
        {
            if (!previousSpace && !previousNewline)
            {
                collapsed.push_back(' ');
                previousSpace = true;
            }

            continue;
        }

        collapsed.push_back(character);
        previousSpace = false;
        previousNewline = false;
    }

    while (!collapsed.empty() && (collapsed.back() == ' ' || collapsed.back() == '\n'))
    {
        collapsed.pop_back();
    }

    std::size_t first = 0;
    while (first < collapsed.size() && (collapsed[first] == ' ' || collapsed[first] == '\n'))
    {
        ++first;
    }

    return collapsed.substr(first);
}

std::string NormalizeStylePreserving(const std::string& input)
{
    std::string normalized;
    normalized.reserve(input.size());

    std::size_t index = 0;
    if (input.size() >= 3
        && static_cast<unsigned char>(input[0]) == 0xEF
        && static_cast<unsigned char>(input[1]) == 0xBB
        && static_cast<unsigned char>(input[2]) == 0xBF)
    {
        index = 3;
    }

    for (; index < input.size(); ++index)
    {
        const char character = input[index];
        if (character == '\r')
        {
            normalized.push_back('\n');
            if (index + 1 < input.size() && input[index + 1] == '\n')
            {
                ++index;
            }
            continue;
        }

        normalized.push_back(character);
    }

    return normalized;
}

bool IsSupportedNormalizerName(const std::string& normalizerName)
{
    return normalizerName == kLegacyEnglishNormalizerName
        || normalizerName == kStylePreservingNormalizerName;
}

std::string NormalizeForTokenizer(const std::string& input, const std::string& normalizerName)
{
    if (normalizerName == kLegacyEnglishNormalizerName)
    {
        return NormalizeForTokenizer(input);
    }

    if (normalizerName == kStylePreservingNormalizerName)
    {
        return NormalizeStylePreserving(input);
    }

    throw std::runtime_error("Unsupported tokenizer normalizer: '" + normalizerName + "'");
}

namespace
{
bool IsLowercaseHex(const std::string& value, std::size_t length)
{
    if (value.size() != length)
    {
        return false;
    }
    for (char character : value)
    {
        if (!((character >= '0' && character <= '9') || (character >= 'a' && character <= 'f')))
        {
            return false;
        }
    }
    return true;
}
}

TokenizerManifestIdentity ValidateTokenizerManifestIdentity(
    const std::string& manifestText,
    const std::string& actualModelSha256,
    const std::filesystem::path& manifestPath)
{
    TokenizerManifestIdentity identity;

    const std::optional<std::string> normalizerName =
        ExtractManifestString(manifestText, "normalizer_name", manifestPath);
    if (!normalizerName || normalizerName->empty())
    {
        throw std::runtime_error("Shared tokenizer manifest is missing normalizer_name: " + manifestPath.string());
    }
    if (!IsSupportedNormalizerName(*normalizerName))
    {
        throw std::runtime_error(
            "Shared tokenizer manifest declares an unsupported normalizer_name '" + *normalizerName
            + "': " + manifestPath.string());
    }
    identity.normalizerName = *normalizerName;

    const std::optional<std::string> version = ExtractManifestString(manifestText, "tokenizer_version", manifestPath);
    if (!version || version->empty())
    {
        throw std::runtime_error("Shared tokenizer manifest is missing tokenizer_version: " + manifestPath.string());
    }
    identity.tokenizerVersion = *version;

    const std::string v0002Prefix = kTokenizerV0002VersionPrefix;
    bool hashRequired = false;
    std::string expectedNormalizer;
    if (*version == kTokenizerV0001Version)
    {
        expectedNormalizer = kLegacyEnglishNormalizerName;
    }
    else if (version->rfind(v0002Prefix, 0) == 0 && IsLowercaseHex(version->substr(v0002Prefix.size()), 8))
    {
        expectedNormalizer = kStylePreservingNormalizerName;
        hashRequired = true;
    }
    else
    {
        throw std::runtime_error(
            "Shared tokenizer manifest declares an unsupported tokenizer_version '" + *version
            + "' (expected tokenizer-v0001 or tokenizer-v0002-<8 hex>): " + manifestPath.string());
    }

    if (identity.normalizerName != expectedNormalizer)
    {
        throw std::runtime_error(
            "Shared tokenizer manifest normalizer_name '" + identity.normalizerName
            + "' is incorrect for tokenizer_version '" + *version + "' (requires '" + expectedNormalizer
            + "'): " + manifestPath.string());
    }

    const std::optional<std::string> declaredModelHash =
        ExtractManifestString(manifestText, "model_sha256", manifestPath);
    if (!declaredModelHash)
    {
        if (hashRequired)
        {
            throw std::runtime_error(
                "Shared tokenizer manifest is missing model_sha256, which is required for " + *version + ": "
                + manifestPath.string());
        }
        return identity;
    }
    if (!IsLowercaseHex(*declaredModelHash, 64))
    {
        throw std::runtime_error(
            "Shared tokenizer manifest declares an invalid model_sha256 '" + *declaredModelHash
            + "' (expected 64 lowercase hex digits): " + manifestPath.string());
    }
    if (*declaredModelHash != actualModelSha256)
    {
        throw std::runtime_error(
            "Shared tokenizer model SHA-256 does not match its manifest " + manifestPath.string()
            + ": expected " + *declaredModelHash + ", actual " + actualModelSha256);
    }
    identity.declaredModelSha256 = *declaredModelHash;
    return identity;
}

struct SharedTokenizer::Impl
{
    sentencepiece::SentencePieceProcessor processor;
};

SharedTokenizer::SharedTokenizer(
    const std::string& serializedModelIn,
    const std::vector<TokenDefinition>& tokensIn,
    const std::map<std::string, int>& specialTokenIdsIn,
    const std::string& tokenizerTypeIn,
    const std::string& normalizerNameIn)
    : tokens(tokensIn),
      specialTokenIds(specialTokenIdsIn),
      serializedModel(serializedModelIn),
      tokenizerType(tokenizerTypeIn),
      normalizerName(normalizerNameIn),
      impl(std::make_shared<Impl>())
{
    if (!IsSupportedNormalizerName(normalizerName))
    {
        throw std::runtime_error("Unsupported tokenizer normalizer: '" + normalizerName + "'");
    }
    CheckSentencePieceStatus(
        impl->processor.LoadFromSerializedProto(serializedModel),
        "Unable to load serialized SentencePiece model");
}

SharedTokenizer SharedTokenizer::LoadFromFile(const std::filesystem::path& modelPath)
{
    return LoadFromFile(modelPath, modelPath.parent_path() / "shared_tokenizer.manifest.json");
}

SharedTokenizer SharedTokenizer::LoadFromFile(
    const std::filesystem::path& modelPath,
    const std::filesystem::path& manifestPath)
{
    const std::string serialized = ReadBinaryFile(modelPath, "tokenizer model");
    if (!std::filesystem::exists(manifestPath))
    {
        throw std::runtime_error(
            "Shared tokenizer manifest is missing: " + manifestPath.string()
            + " (required to select the normalizer for " + modelPath.string() + ")");
    }
    const std::string manifestText = ReadBinaryFile(manifestPath, "tokenizer manifest");

    // Manifest/model identity: version, version-specific normalizer and model_sha256 (required for
    // tokenizer-v0002-*, optional for hash-less tokenizer-v0001 manifests).
    const TokenizerManifestIdentity identity =
        ValidateTokenizerManifestIdentity(manifestText, Sha256Hex(serialized), manifestPath);

    const std::optional<std::string> declaredType =
        ExtractManifestString(manifestText, "tokenizer_type", manifestPath);
    if (declaredType && *declaredType != "sentencepiece_bpe_v1")
    {
        throw std::runtime_error(
            "Shared tokenizer manifest tokenizer_type '" + *declaredType
            + "' is not a SentencePiece model: " + manifestPath.string());
    }

    if (serialized.rfind("MODEL_VERSION\t", 0) == 0)
    {
        throw std::runtime_error(
            "Shared tokenizer manifest " + manifestPath.string()
            + " describes a SentencePiece model, but the model file is a legacy text model: " + modelPath.string());
    }

    SharedTokenizer tokenizer = LoadFromString(serialized, identity.normalizerName);

    // Shape identity, the only model identity a hash-less (tokenizer-v0001) manifest can offer: a v0001
    // manifest declares 4 special tokens, a v0002 manifest 512, so pairing either with the other's model fails.
    const std::optional<std::size_t> declaredVocabSize =
        ExtractManifestUnsigned(manifestText, "learned_vocab_size", manifestPath);
    if (declaredVocabSize && *declaredVocabSize != tokenizer.GetVocabSize())
    {
        throw std::runtime_error(
            "Shared tokenizer manifest learned_vocab_size " + std::to_string(*declaredVocabSize)
            + " does not match the model vocabulary size " + std::to_string(tokenizer.GetVocabSize())
            + ": " + manifestPath.string());
    }
    const std::optional<std::size_t> declaredSpecialCount =
        ExtractManifestUnsigned(manifestText, "special_token_count", manifestPath);
    if (declaredSpecialCount && *declaredSpecialCount != tokenizer.GetSpecialTokenIds().size())
    {
        throw std::runtime_error(
            "Shared tokenizer manifest special_token_count " + std::to_string(*declaredSpecialCount)
            + " does not match the model's special tokens " + std::to_string(tokenizer.GetSpecialTokenIds().size())
            + ": " + manifestPath.string());
    }

    return tokenizer;
}

SharedTokenizer SharedTokenizer::LoadFromString(const std::string& serializedModel, const std::string& normalizerName)
{
    if (serializedModel.rfind("MODEL_VERSION\t", 0) == 0)
    {
        return LoadLegacyTextModel(serializedModel);
    }

    if (!IsSupportedNormalizerName(normalizerName))
    {
        throw std::runtime_error(
            "Unsupported tokenizer normalizer for serialized SentencePiece load: '" + normalizerName + "'");
    }

    auto impl = std::make_shared<Impl>();
    CheckSentencePieceStatus(
        impl->processor.LoadFromSerializedProto(serializedModel),
        "Unable to load serialized SentencePiece model");

    SharedTokenizer tokenizer;
    tokenizer.serializedModel = serializedModel;
    tokenizer.tokenizerType = "sentencepiece_bpe_v1";
    tokenizer.normalizerName = normalizerName;
    tokenizer.specialTokenIds = BuildSpecialTokenIds(impl->processor);
    tokenizer.tokens = BuildTokenDefinitions(impl->processor);
    tokenizer.impl = std::move(impl);
    return tokenizer;
}

std::vector<int> SharedTokenizer::Encode(const std::string& input) const
{
    if (!impl)
    {
        throw std::runtime_error("Tokenizer model is not loaded.");
    }

    std::vector<int> tokenIds;
    CheckSentencePieceStatus(
        impl->processor.Encode(NormalizeForTokenizer(input, normalizerName), &tokenIds),
        "Tokenizer encode failed");
    return tokenIds;
}

std::vector<int> SharedTokenizer::EncodeNormalized(const std::string& normalizedInput) const
{
    if (!impl)
    {
        throw std::runtime_error("Tokenizer model is not loaded.");
    }

    std::vector<int> tokenIds;
    CheckSentencePieceStatus(
        impl->processor.Encode(normalizedInput, &tokenIds),
        "Tokenizer encode failed");
    return tokenIds;
}

std::string SharedTokenizer::Decode(const std::vector<int>& tokenIds) const
{
    if (!impl)
    {
        throw std::runtime_error("Tokenizer model is not loaded.");
    }

    std::string decoded;
    CheckSentencePieceStatus(
        impl->processor.Decode(tokenIds, &decoded),
        "Tokenizer decode failed");
    return decoded;
}

std::vector<std::string> SharedTokenizer::DescribeTokens(const std::vector<int>& tokenIds) const
{
    if (!impl)
    {
        throw std::runtime_error("Tokenizer model is not loaded.");
    }

    std::vector<std::string> descriptions;
    descriptions.reserve(tokenIds.size());

    for (int tokenId : tokenIds)
    {
        if (tokenId < 0 || tokenId >= impl->processor.GetPieceSize())
        {
            throw std::runtime_error("Unknown token id during token description.");
        }

        const std::string& piece = impl->processor.IdToPiece(tokenId);
        const bool special =
            impl->processor.IsControl(tokenId) || impl->processor.IsUnknown(tokenId)
            || tokenId == impl->processor.pad_id() || tokenId == impl->processor.bos_id()
            || tokenId == impl->processor.eos_id();
        descriptions.push_back(special ? piece : EscapeVisible(piece));
    }

    return descriptions;
}

std::size_t SharedTokenizer::GetVocabSize() const noexcept
{
    return tokens.size();
}

const std::vector<TokenDefinition>& SharedTokenizer::GetTokens() const noexcept
{
    return tokens;
}

const std::map<std::string, int>& SharedTokenizer::GetSpecialTokenIds() const noexcept
{
    return specialTokenIds;
}

const std::string& SharedTokenizer::GetTokenizerType() const noexcept
{
    return tokenizerType;
}

const std::string& SharedTokenizer::GetNormalizerName() const noexcept
{
    return normalizerName;
}

std::string SharedTokenizer::SerializeModel() const
{
    return serializedModel;
}

std::string SharedTokenizer::SerializeVocab() const
{
    std::ostringstream stream;
    stream << "id\tkind\tlabel\tpiece_hex\tvisible_piece\n";

    for (const TokenDefinition& token : tokens)
    {
        const std::string visiblePiece = token.special ? token.label : EscapeVisible(token.piece);
        stream << token.id
               << "\t" << (token.special ? "special" : "piece")
               << "\t" << token.label
               << "\t" << (token.special ? std::string() : EncodeHex(token.piece))
               << "\t" << visiblePiece
               << "\n";
    }

    return stream.str();
}

SharedTokenizer SharedTokenizer::LoadLegacyTextModel(const std::string& serializedLegacyModel)
{
    std::istringstream stream(serializedLegacyModel);
    std::string line;
    std::string tokenizerType = "byte_bpe_v1";
    std::string normalizerName = kLegacyEnglishNormalizerName;
    std::vector<TokenDefinition> legacyTokens;
    std::map<std::string, int> legacySpecialTokenIds;

    while (std::getline(stream, line))
    {
        if (line.empty())
        {
            continue;
        }

        if (line.rfind("TOKENIZER_TYPE\t", 0) == 0)
        {
            tokenizerType = line.substr(std::string("TOKENIZER_TYPE\t").size());
            continue;
        }

        if (line.rfind("NORMALIZER\t", 0) == 0)
        {
            normalizerName = line.substr(std::string("NORMALIZER\t").size());
            continue;
        }

        if (line.rfind("SPECIAL\t", 0) == 0)
        {
            const std::vector<std::string> fields = SplitTabLine(line);
            if (fields.size() != 3)
            {
                throw std::runtime_error("Malformed SPECIAL line in tokenizer model.");
            }

            legacySpecialTokenIds[fields[1]] = std::stoi(fields[2]);
            continue;
        }

        if (line.rfind("TOKEN\t", 0) == 0)
        {
            const std::vector<std::string> fields = SplitTabLine(line);
            if (fields.size() != 5)
            {
                throw std::runtime_error("Malformed TOKEN line in tokenizer model.");
            }

            TokenDefinition token;
            token.id = std::stoi(fields[1]);
            token.special = fields[2] == "special";
            token.label = fields[3];
            token.piece = token.special ? std::string() : DecodeHex(fields[4]);
            legacyTokens.push_back(std::move(token));
        }
    }

    throw std::runtime_error(
        "Legacy byte_bpe_v1 tokenizer models are no longer executable by the scalable tokenizer runtime. "
        "Retrain the shared tokenizer to produce a SentencePiece-backed model.");
}

std::string SharedTokenizer::EncodeHex(const std::string& value)
{
    static const char HEX[] = "0123456789abcdef";
    std::string encoded;
    encoded.reserve(value.size() * 2);

    for (unsigned char byte : value)
    {
        encoded.push_back(HEX[(byte >> 4) & 0x0F]);
        encoded.push_back(HEX[byte & 0x0F]);
    }

    return encoded;
}

std::string SharedTokenizer::DecodeHex(const std::string& value)
{
    if ((value.size() % 2) != 0)
    {
        throw std::runtime_error("Malformed tokenizer hex payload.");
    }

    std::string decoded;
    decoded.reserve(value.size() / 2);

    for (std::size_t index = 0; index < value.size(); index += 2)
    {
        const int high = HexValue(value[index]);
        const int low = HexValue(value[index + 1]);
        decoded.push_back(static_cast<char>((high << 4) | low));
    }

    return decoded;
}

std::string SharedTokenizer::EscapeVisible(const std::string& value)
{
    std::string escaped = NormalizeVisibleWhitespaceMarkers(value);
    std::ostringstream stream;

    for (unsigned char character : escaped)
    {
        if (character == '\n')
        {
            stream << "\\n";
            continue;
        }

        if (character == '\r')
        {
            stream << "\\r";
            continue;
        }

        if (character == '\t')
        {
            stream << "\\t";
            continue;
        }

        if (character >= 0x20 && character != 0x7F)
        {
            stream << static_cast<char>(character);
            continue;
        }

        stream << "\\x";
        static const char HEX[] = "0123456789abcdef";
        stream << HEX[(character >> 4) & 0x0F] << HEX[character & 0x0F];
    }

    return stream.str();
}
}
