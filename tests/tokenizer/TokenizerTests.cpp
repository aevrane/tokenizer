#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include <arrow/api.h>
#include <arrow/io/api.h>
#include <parquet/arrow/writer.h>

#include "tokenizer/ParquetCorpusIngestion.h"
#include "tokenizer/SharedTokenizer.h"
#include "tokenizer/SpecialTokenTaxonomy.h"
#include "tokenizer/StrongHash.h"
#include "tokenizer/TokenizerPipeline.h"

namespace
{
void AssertTrue(bool condition, const std::string& message)
{
    if (!condition)
    {
        throw std::runtime_error(message);
    }
}

template <typename T>
T ValueOrThrow(arrow::Result<T> result, const std::string& context)
{
    if (!result.ok())
    {
        throw std::runtime_error(context + ": " + result.status().ToString());
    }

    return std::move(result).ValueOrDie();
}

void CheckStatus(const arrow::Status& status, const std::string& context)
{
    if (!status.ok())
    {
        throw std::runtime_error(context + ": " + status.ToString());
    }
}

std::filesystem::path GetFixtureRoot()
{
    return std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures" / "tokenizer_repo";
}

std::filesystem::path MakeTempRoot(const std::string& name)
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / name;
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root);
    return root;
}

std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open())
    {
        throw std::runtime_error("Unable to open file: " + path.string());
    }

    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

std::size_t CountOccurrences(const std::string& text, const std::string& needle)
{
    std::size_t count = 0;
    for (std::size_t position = text.find(needle); position != std::string::npos;
         position = text.find(needle, position + needle.size()))
    {
        ++count;
    }
    return count;
}

std::vector<std::string> SplitLines(const std::string& text)
{
    std::vector<std::string> lines;
    std::istringstream stream(text);
    std::string line;

    while (std::getline(stream, line))
    {
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        if (!line.empty())
        {
            lines.push_back(line);
        }
    }

    return lines;
}

void WriteTextFile(const std::filesystem::path& path, const std::string& content)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream.is_open())
    {
        throw std::runtime_error("Unable to write file: " + path.string());
    }
    stream << content;
}

void CopyDirectoryRecursive(const std::filesystem::path& source, const std::filesystem::path& destination)
{
    std::filesystem::create_directories(destination);
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(source))
    {
        const std::filesystem::path relativePath = std::filesystem::relative(entry.path(), source);
        const std::filesystem::path targetPath = destination / relativePath;
        if (entry.is_directory())
        {
            std::filesystem::create_directories(targetPath);
        }
        else if (entry.is_regular_file())
        {
            std::filesystem::create_directories(targetPath.parent_path());
            std::filesystem::copy_file(entry.path(), targetPath, std::filesystem::copy_options::overwrite_existing);
        }
    }
}

void WriteParquetFile(
    const std::filesystem::path& path,
    const std::string& textColumnName,
    const std::vector<std::string>& texts,
    std::size_t rowGroupSize)
{
    arrow::StringBuilder idBuilder;
    arrow::StringBuilder textBuilder;

    for (std::size_t index = 0; index < texts.size(); ++index)
    {
        CheckStatus(idBuilder.Append("source-" + std::to_string(index)), "Append id");
        CheckStatus(textBuilder.Append(texts[index]), "Append text");
    }

    std::shared_ptr<arrow::Array> ids;
    std::shared_ptr<arrow::Array> textArray;
    CheckStatus(idBuilder.Finish(&ids), "Finish id array");
    CheckStatus(textBuilder.Finish(&textArray), "Finish text array");

    const std::shared_ptr<arrow::Schema> schema = arrow::schema({
        arrow::field("source_id", arrow::utf8()),
        arrow::field(textColumnName, arrow::utf8())
    });
    const std::shared_ptr<arrow::Table> table = arrow::Table::Make(schema, {ids, textArray});

    const std::shared_ptr<parquet::WriterProperties> writerProps =
        parquet::WriterProperties::Builder().build();
    const std::shared_ptr<parquet::ArrowWriterProperties> arrowWriterProps =
        parquet::ArrowWriterProperties::Builder().store_schema()->build();

    std::shared_ptr<arrow::io::FileOutputStream> output =
        ValueOrThrow(arrow::io::FileOutputStream::Open(path.string()), "Open parquet output");

    CheckStatus(
        parquet::arrow::WriteTable(
            *table,
            arrow::default_memory_pool(),
            output,
            static_cast<int64_t>(rowGroupSize),
            writerProps,
            arrowWriterProps),
        "Write parquet table");
}

std::string ReadAllCorpusText(const std::filesystem::path& outputRoot)
{
    const std::filesystem::path corpusRoot = outputRoot / "exports" / "tokenizer" / "parquet_corpus";
    std::vector<std::filesystem::path> shards;

    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(corpusRoot))
    {
        if (entry.is_regular_file() && entry.path().extension() == ".txt")
        {
            shards.push_back(entry.path());
        }
    }

    std::sort(shards.begin(), shards.end());

    std::string corpus;
    for (const std::filesystem::path& shard : shards)
    {
        corpus += ReadFile(shard);
    }

    return corpus;
}

void RunTrainingFixtureTest()
{
    Mina::Tokenizer::TokenizerTrainingConfig config;
    config.targetVocabSize = 512;
    config.maxPieceLength = 12;

    const std::filesystem::path fixtureRoot = GetFixtureRoot();
    config.corpusTextRoot = fixtureRoot / "corpus";
    const Mina::Tokenizer::TokenizerTrainer trainer;
    const Mina::Tokenizer::TokenizerArtifacts artifacts = trainer.BuildArtifacts(
        fixtureRoot,
        fixtureRoot / "dataset",
        config);

    AssertTrue(artifacts.manifest.learnedVocabSize == 512, "Tokenizer vocab size should match requested fixture size.");
    AssertTrue(artifacts.manifest.trainingTextCount > 0, "Selected training input should not be empty.");
    AssertTrue(artifacts.manifest.scannedTrainingTextCount > 0, "Scanned training corpus should not be empty.");
    AssertTrue(artifacts.manifest.guaranteedTrainingTextCount > 0,
        "Guaranteed training inputs should not be empty for the fixture corpus.");
    AssertTrue(artifacts.manifest.trainingTextCount >= artifacts.manifest.guaranteedTrainingTextCount,
        "Selected training input should include the guaranteed training examples.");
    AssertTrue(artifacts.manifest.heldOutTextCount == 3, "Unexpected tokenizer held-out text count for fixture corpus.");
    AssertTrue(artifacts.manifest.specialTokenIds.at("<unk>") == 0, "Expected <unk> special token id.");
    AssertTrue(artifacts.manifest.specialTokenIds.at("<pad>") == 3, "Expected <pad> special token id.");
    AssertTrue(artifacts.manifest.sourceFiles.size() == 7, "Expected corpus text files, four exports, and corpus inventory.");
    AssertTrue(artifacts.reportText.find("unknown tokens on held-out sample: `0`") != std::string::npos,
        "Tokenizer report should state zero unknown tokens.");
    AssertTrue(artifacts.reportText.find("final bounded SentencePiece input") != std::string::npos,
        "Tokenizer report should distinguish selected training lines from scanned corpus size.");
    AssertTrue(artifacts.samplesText.find("source attribution") != std::string::npos,
        "Tokenizer sample report should include attribution category.");
    AssertTrue(artifacts.samplesText.find("[ws]The") != std::string::npos,
        "Tokenizer sample report should render SentencePiece whitespace pieces with ASCII-safe markers.");
    AssertTrue(artifacts.samplesText.find("\xC3\xA2\xE2\x80\x93") == std::string::npos,
        "Tokenizer sample report should not leak mojibake whitespace markers.");
    AssertTrue(artifacts.manifestText.find("\"kind\": \"parquet_corpus_text\"") != std::string::npos,
        "Tokenizer manifest should record the shard corpus input kind.");
    AssertTrue(artifacts.manifestText.find("\"kind\": \"supplemental_corpus_text\"") != std::string::npos,
        "Tokenizer manifest should record the supplemental corpus input kind.");
}

void RunRun3SpecialTokenTaxonomyTest()
{
    const std::vector<Mina::Tokenizer::SpecialTokenCategory>& categories =
        Mina::Tokenizer::GetRun3ArchitecturalTokenCategories();
    const std::vector<std::string>& architectural =
        Mina::Tokenizer::GetRun3ArchitecturalTokens();
    const std::vector<std::string>& controls =
        Mina::Tokenizer::GetRun3ControlTokens();
    // 12a71ed added a 17th category (Operational Mode / Containment, 56 tokens) without updating this test;
    // 452 + 56 = 508 architectural tokens matches tokenizer-v0002-c5a9ebbf architectural_special_token_count.
    const std::vector<std::size_t> expectedCategoryCounts = {
        16, 25, 35, 16, 19, 23, 73, 20,
        23, 11, 28, 22, 16, 9, 92, 24, 56
    };

    AssertTrue(categories.size() == expectedCategoryCounts.size(),
        "Run 3 taxonomy should contain seventeen categories.");
    for (std::size_t index = 0; index < categories.size(); ++index)
    {
        AssertTrue(categories[index].tokens.size() == expectedCategoryCounts[index],
            "Run 3 category count mismatch for " + categories[index].name + ".");
    }
    AssertTrue(architectural.size() == Mina::Tokenizer::RUN3_ARCHITECTURAL_TOKEN_COUNT,
        "Run 3 taxonomy should preserve all 508 architectural tokens.");
    AssertTrue(architectural.size() == 508, "Run 3 architectural token count should be 508 (tokenizer-v0002).");
    AssertTrue(controls.size() == Mina::Tokenizer::RUN3_CONTROL_TOKEN_COUNT,
        "Run 3 tokenizer should retain four SentencePiece control tokens.");
    AssertTrue(
        Mina::Tokenizer::RUN3_TOTAL_SPECIAL_TOKEN_COUNT == 512
            && Mina::Tokenizer::RUN3_NON_SPECIAL_PIECE_BUDGET == 31488,
        "Run 3 vocabulary arithmetic should be 512 special and 31,488 non-special pieces (tokenizer-v0002 manifest).");

    std::unordered_set<std::string> unique;
    for (const std::string& token : architectural)
    {
        AssertTrue(unique.insert(token).second, "Duplicate Run 3 architectural token: " + token);
    }
    for (const std::string& token : controls)
    {
        AssertTrue(unique.insert(token).second, "Control token collides with Run 3 taxonomy: " + token);
    }
    AssertTrue(unique.size() == Mina::Tokenizer::RUN3_TOTAL_SPECIAL_TOKEN_COUNT,
        "All 512 Run 3 special-token strings should be distinct.");
}

void RunRun3SpecialTokenAtomicRoundTripTest()
{
    Mina::Tokenizer::TokenizerTrainingConfig config;
    config.targetVocabSize = 1024;
    config.specialTokens = Mina::Tokenizer::GetRun3ArchitecturalTokens();

    const std::filesystem::path fixtureRoot = GetFixtureRoot();
    config.corpusTextRoot = fixtureRoot / "corpus";
    const Mina::Tokenizer::TokenizerTrainer trainer;
    const Mina::Tokenizer::TokenizerArtifacts artifacts = trainer.BuildArtifacts(
        fixtureRoot,
        fixtureRoot / "dataset",
        config);

    AssertTrue(
        artifacts.manifest.specialTokenCount == Mina::Tokenizer::RUN3_TOTAL_SPECIAL_TOKEN_COUNT,
        "Trained Run 3 fixture should register all Run 3 special tokens.");
    AssertTrue(!artifacts.tokenMapText.empty(),
        "Run 3 training should emit the canonical special-token map.");

    const std::vector<std::string>& architectural =
        Mina::Tokenizer::GetRun3ArchitecturalTokens();
    for (std::size_t index = 0; index < architectural.size(); ++index)
    {
        const std::string& token = architectural[index];
        const int expectedId = static_cast<int>(Mina::Tokenizer::RUN3_CONTROL_TOKEN_COUNT + index);
        const auto idIt = artifacts.manifest.specialTokenIds.find(token);
        AssertTrue(idIt != artifacts.manifest.specialTokenIds.end(),
            "Missing Run 3 special token in trained model: " + token);
        AssertTrue(idIt->second == expectedId,
            "Run 3 special token ID is not stable and contiguous: " + token);

        const std::vector<int> encoded = artifacts.tokenizer.Encode(token);
        AssertTrue(encoded.size() == 1 && encoded.front() == expectedId,
            "Run 3 special token should encode atomically: " + token);
        AssertTrue(artifacts.tokenizer.Decode(encoded) == token,
            "Run 3 special token should decode exactly: " + token);
    }

    const std::filesystem::path outputRoot =
        MakeTempRoot("mina_run3_immutable_tokenizer_write_test");
    const std::filesystem::path v1Model =
        outputRoot / "manifests" / "tokenizer" / "shared_tokenizer.model";
    WriteTextFile(v1Model, "active-v1-model-must-not-change");

    Mina::Tokenizer::TokenizerWriteOptions writeOptions;
    writeOptions.outputRoot = outputRoot;
    std::string error;
    AssertTrue(trainer.WriteArtifacts(artifacts, writeOptions, error),
        "First immutable v2 artifact write should succeed: " + error);
    AssertTrue(ReadFile(v1Model) == "active-v1-model-must-not-change",
        "Writing v2 must not modify the active v1 tokenizer model.");

    const std::filesystem::path versionRoot =
        outputRoot / "manifests" / "tokenizer" / artifacts.manifest.tokenizerVersion;
    AssertTrue(std::filesystem::exists(versionRoot / "shared_tokenizer.model"),
        "V2 model should be written beneath its content-derived version directory.");
    AssertTrue(std::filesystem::exists(versionRoot / "shared_tokenizer.normalizer.json"),
        "V2 normalizer definition should be a separately hashable artifact.");
    AssertTrue(std::filesystem::exists(versionRoot / "shared_tokenizer.special_tokens.tsv"),
        "V2 canonical token map should be a separately hashable artifact.");

    error.clear();
    AssertTrue(!trainer.WriteArtifacts(artifacts, writeOptions, error),
        "Second write of the same immutable v2 identity must fail closed.");
    AssertTrue(error.find("Refusing to overwrite") != std::string::npos,
        "Immutable v2 overwrite failure should explain the refusal.");
}

void RunEncodeDecodeRoundTripTest()
{
    Mina::Tokenizer::TokenizerTrainingConfig config;
    config.targetVocabSize = 512;

    const std::filesystem::path fixtureRoot = GetFixtureRoot();
    config.corpusTextRoot = fixtureRoot / "corpus";
    const Mina::Tokenizer::TokenizerTrainer trainer;
    const Mina::Tokenizer::TokenizerArtifacts artifacts = trainer.BuildArtifacts(
        fixtureRoot,
        fixtureRoot / "dataset",
        config);

    const std::string sample = "The available inputs do not provide enough evidence, so the shell should preserve uncertainty.";
    const std::vector<int> tokenIds = artifacts.tokenizer.Encode(sample);
    const std::string decoded = artifacts.tokenizer.Decode(tokenIds);

    AssertTrue(!tokenIds.empty(), "Encoded token ids should not be empty.");
    AssertTrue(artifacts.tokenizer.GetNormalizerName() == Mina::Tokenizer::kStylePreservingNormalizerName,
        "Trained tokenizer should carry the run3 training normalizer.");
    AssertTrue(decoded == Mina::Tokenizer::NormalizeForTokenizer(sample, artifacts.tokenizer.GetNormalizerName()),
        "Tokenizer decode should round-trip text normalized by the tokenizer's own normalizer.");
}

void RunStylePreservingNormalizerTest()
{
    const std::string sample =
        "\xEF\xBB\xBF  Curly \xE2\x80\x9C" "quotes" "\xE2\x80\x9D"
        "\tand" "\xE2\x80\x94" "dash\r\n\r\nNext  line" "\xE2\x80\xA6" "  ";
    const std::string expected =
        "  Curly \xE2\x80\x9C" "quotes" "\xE2\x80\x9D"
        "\tand" "\xE2\x80\x94" "dash\n\nNext  line" "\xE2\x80\xA6" "  ";

    AssertTrue(
        Mina::Tokenizer::NormalizeForTokenizer(sample, Mina::Tokenizer::kStylePreservingNormalizerName) == expected,
        "Run 3 normalizer should preserve stylistic punctuation, tabs, repeated newlines, and spaces.");
    AssertTrue(Mina::Tokenizer::NormalizeStylePreserving(sample) == expected,
        "NormalizeStylePreserving and the run3 dispatcher entry should agree.");

    // The one-argument function is the frozen legacy english_project_v1 normalizer (3b70a19 body).
    const std::string legacy = Mina::Tokenizer::NormalizeForTokenizer(sample);
    AssertTrue(legacy == Mina::Tokenizer::NormalizeForTokenizer(sample, Mina::Tokenizer::kLegacyEnglishNormalizerName),
        "Legacy dispatcher entry should equal the one-argument legacy normalizer.");
    AssertTrue(legacy != expected, "Legacy normalizer must not be style-preserving.");
    AssertTrue(Mina::Tokenizer::NormalizeForTokenizer("  a\t \tb\r\n\r\nc  ") == "a b\nc",
        "Legacy normalizer should collapse whitespace and newline runs and trim.");

    bool threw = false;
    try
    {
        (void)Mina::Tokenizer::NormalizeForTokenizer(sample, "not_a_normalizer");
    }
    catch (const std::exception&)
    {
        threw = true;
    }
    AssertTrue(threw, "Unknown normalizer names must fail closed.");
}

void RunDeterministicArtifactTest()
{
    Mina::Tokenizer::TokenizerTrainingConfig config;
    config.targetVocabSize = 512;

    const std::filesystem::path fixtureRoot = GetFixtureRoot();
    config.corpusTextRoot = fixtureRoot / "corpus";
    const Mina::Tokenizer::TokenizerTrainer trainer;
    const Mina::Tokenizer::TokenizerArtifacts first = trainer.BuildArtifacts(
        fixtureRoot,
        fixtureRoot / "dataset",
        config);
    const Mina::Tokenizer::TokenizerArtifacts second = trainer.BuildArtifacts(
        fixtureRoot,
        fixtureRoot / "dataset",
        config);

    AssertTrue(first.modelText == second.modelText, "Tokenizer model generation should be deterministic.");
    AssertTrue(first.vocabText == second.vocabText, "Tokenizer vocab generation should be deterministic.");
    AssertTrue(first.manifestText == second.manifestText, "Tokenizer manifest generation should be deterministic.");
}

void RunUnsupportedPromptExclusionTest()
{
    Mina::Tokenizer::TokenizerTrainingConfig config;
    config.targetVocabSize = 512;

    const std::filesystem::path fixtureRoot = GetFixtureRoot();
    config.corpusTextRoot = fixtureRoot / "corpus";
    const Mina::Tokenizer::TokenizerTrainer trainer;
    const Mina::Tokenizer::TokenizerArtifacts artifacts = trainer.BuildArtifacts(
        fixtureRoot,
        fixtureRoot / "dataset",
        config);

    const auto supervisedSource = std::find_if(
        artifacts.manifest.sourceFiles.begin(),
        artifacts.manifest.sourceFiles.end(),
        [](const Mina::Tokenizer::TokenizerSourceFile& source)
        {
            return source.relativePath == "exports/small_supervised/small_supervised.jsonl";
        });
    AssertTrue(supervisedSource != artifacts.manifest.sourceFiles.end(), "Expected small supervised source entry.");
    AssertTrue(supervisedSource->characterCount > 0, "Expected supervised outputs to be counted.");
    AssertTrue(artifacts.manifest.trainingTextCount > 0,
        "Small supervised prompts for code/math-heavy requests should not cause the selected training input to be empty.");
}

void RunMissingOptionalProjectExportTest()
{
    Mina::Tokenizer::TokenizerTrainingConfig config;
    config.targetVocabSize = 512;

    const std::filesystem::path fixtureRoot = GetFixtureRoot();
    const std::filesystem::path tempRoot = MakeTempRoot("mina_tokenizer_missing_export_test");
    CopyDirectoryRecursive(fixtureRoot, tempRoot);
    std::filesystem::remove(tempRoot / "exports" / "base_training" / "base_training.jsonl");
    config.corpusTextRoot = tempRoot / "corpus";

    const Mina::Tokenizer::TokenizerTrainer trainer;
    const Mina::Tokenizer::TokenizerArtifacts artifacts = trainer.BuildArtifacts(
        tempRoot,
        tempRoot / "dataset",
        config);

    const auto baseSource = std::find_if(
        artifacts.manifest.sourceFiles.begin(),
        artifacts.manifest.sourceFiles.end(),
        [](const Mina::Tokenizer::TokenizerSourceFile& source)
        {
            return source.relativePath == "exports/base_training/base_training.jsonl";
        });
    AssertTrue(baseSource != artifacts.manifest.sourceFiles.end(), "Expected missing base export source entry.");
    AssertTrue(!baseSource->includedInTraining, "Missing optional project export should not be included in training.");
    AssertTrue(baseSource->note.find("skipped") != std::string::npos,
        "Missing optional project export should be recorded as skipped.");
    AssertTrue(artifacts.manifest.trainingTextCount > 0,
        "Missing optional base export should not prevent tokenizer artifact construction.");
}

void RunRun3MandatoryCorpusForceIncludedTest()
{
    Mina::Tokenizer::TokenizerTrainingConfig config;
    config.targetVocabSize = 512;
    config.sampledSentenceCount = 1;

    const std::filesystem::path fixtureRoot = GetFixtureRoot();
    const std::filesystem::path tempRoot = MakeTempRoot("mina_tokenizer_run3_force_include_test");
    const std::filesystem::path corpusRoot = tempRoot / "corpus";
    CopyDirectoryRecursive(fixtureRoot / "corpus", corpusRoot);
    WriteTextFile(
        corpusRoot / "phase3_forced" / "confessions_tagged.txt",
        "<|human|>\nmandatory confession text should be included without sampling.\n");
    WriteTextFile(
        corpusRoot / "phase3_forced" / "kevin_deegan_clean.txt",
        "<|Kevin-Deegan|>\nmandatory Kevin text should be included without sampling.\n");
    WriteTextFile(
        corpusRoot / "phase3_forced" / "twain_communication.txt",
        "<|Mark-Twain|>\nmandatory Twain letter text should be included without sampling.\n");
    WriteTextFile(
        corpusRoot / "phase3_forced" / "twain_prose.txt",
        "mandatory Twain prose text should be included without sampling.\n");
    WriteTextFile(
        corpusRoot / "phase3_forced" / "twain_prose_labeled_from_original.txt",
        "<|doc-start|>\n<|source:mark_twain_prose|>\n<|chapter:00001|> TEST\nmandatory labeled Twain prose text should be included without sampling.\n");
    config.corpusTextRoot = corpusRoot;

    const Mina::Tokenizer::TokenizerTrainer trainer;
    const Mina::Tokenizer::TokenizerArtifacts artifacts = trainer.BuildArtifacts(
        fixtureRoot,
        fixtureRoot / "dataset",
        config);

    AssertTrue(artifacts.manifest.guaranteedTrainingTextCount >= 12,
        "Run 3 mandatory Confessions, Kevin, and Twain corpus files should be guaranteed.");
    AssertTrue(artifacts.reportText.find("guaranteed training texts included without sampling") != std::string::npos,
        "Tokenizer report should expose guaranteed mandatory corpus inclusion.");
}

void RunSupplementalCorpusAlwaysIncludedTest()
{
    Mina::Tokenizer::TokenizerTrainingConfig config;
    config.targetVocabSize = 512;
    config.sampledSentenceCount = 1;

    const std::filesystem::path fixtureRoot = GetFixtureRoot();
    config.corpusTextRoot = fixtureRoot / "corpus";
    const Mina::Tokenizer::TokenizerTrainer trainer;
    const Mina::Tokenizer::TokenizerArtifacts artifacts = trainer.BuildArtifacts(
        fixtureRoot,
        fixtureRoot / "dataset",
        config);

    const auto supplementalSource = std::find_if(
        artifacts.manifest.sourceFiles.begin(),
        artifacts.manifest.sourceFiles.end(),
        [](const Mina::Tokenizer::TokenizerSourceFile& source)
        {
            return source.relativePath == "supplemental-conversations.txt";
        });
    AssertTrue(supplementalSource != artifacts.manifest.sourceFiles.end(), "Expected supplemental corpus source entry.");
    AssertTrue(supplementalSource->textCount == 1, "Expected one supplemental corpus line in the fixture.");
    AssertTrue(artifacts.reportText.find("names start with `supplemental-` are always fully included") != std::string::npos,
        "Tokenizer report should explain supplemental always-include behavior.");

    const std::vector<int> tokenIds = artifacts.tokenizer.Encode(
        "Conversation phrasing should remain concise, literal, and non-agentic.");
    AssertTrue(!tokenIds.empty(), "Supplemental fixture sentence should still be tokenizable after low-budget training.");
}

void RunCorpusIndexReuseAndInvalidationTest()
{
    const std::filesystem::path fixtureRoot = GetFixtureRoot();
    const std::filesystem::path tempRoot = MakeTempRoot("mina_tokenizer_corpus_index_test");
    const std::filesystem::path corpusRoot = tempRoot / "corpus";
    const std::filesystem::path progressRoot = tempRoot / "out";
    const std::filesystem::path indexPath = progressRoot / "manifests" / "tokenizer" / "corpus_index.tsv";

    CopyDirectoryRecursive(fixtureRoot / "corpus", corpusRoot);

    Mina::Tokenizer::TokenizerTrainingConfig config;
    config.corpusTextRoot = corpusRoot;
    config.progressRoot = progressRoot;
    config.corpusIndexPath = indexPath;
    config.reuseCorpusIndex = true;

    const Mina::Tokenizer::TokenizerTrainer trainer;
    const Mina::Tokenizer::TokenizerCorpusIndexStatus first = trainer.EnsureCorpusIndex(config);
    AssertTrue(!first.reusedExisting, "First corpus index ensure should scan and write a fresh index.");
    AssertTrue(first.fileCount == 2, "Fixture corpus should contain one shard file and one supplemental file.");
    AssertTrue(std::filesystem::exists(first.indexPath), "Corpus index file should be created.");

    const std::string firstIndexText = ReadFile(first.indexPath);
    AssertTrue(firstIndexText.find("supplemental_corpus_text") != std::string::npos,
        "Corpus index should record the supplemental source kind.");

    const Mina::Tokenizer::TokenizerCorpusIndexStatus second = trainer.EnsureCorpusIndex(config);
    AssertTrue(second.reusedExisting, "Second corpus index ensure should reuse the unchanged cached index.");

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    WriteTextFile(
        corpusRoot / "shard-000000.txt",
        ReadFile(corpusRoot / "shard-000000.txt") + "\nA new indexed line should force corpus index invalidation.\n");

    const Mina::Tokenizer::TokenizerCorpusIndexStatus third = trainer.EnsureCorpusIndex(config);
    AssertTrue(!third.reusedExisting, "Changing a corpus shard should force the cached index to refresh.");

    const std::string refreshedIndexText = ReadFile(third.indexPath);
    AssertTrue(refreshedIndexText != firstIndexText, "Refreshed corpus index should differ after shard mutation.");
}

void RunParquetIngestionResumeTest()
{
    const std::filesystem::path tempRoot = MakeTempRoot("mina_tokenizer_parquet_test");
    const std::filesystem::path datasetRoot = tempRoot / "dataset";
    const std::filesystem::path outputRoot = tempRoot / "output";

    std::filesystem::create_directories(datasetRoot / "nested");
    WriteParquetFile(
        datasetRoot / "a.parquet",
        "raw_text",
        {
            " First sample from raw text. ",
            "Second sample from raw text.",
            "Third sample from raw text.",
            "Fourth sample from raw text."
        },
        2);
    WriteParquetFile(
        datasetRoot / "nested" / "b.parquet",
        "content",
        {
            "Nested content one.",
            "Nested content two."
        },
        2);
    WriteTextFile(datasetRoot / "bad.parquet", "not parquet");

    Mina::Tokenizer::ParquetIngestConfig interruptedConfig;
    interruptedConfig.parquetRoot = datasetRoot;
    interruptedConfig.outputRoot = outputRoot;
    interruptedConfig.batchSizeRows = 1;
    interruptedConfig.shardSizeBytes = 64;
    interruptedConfig.maxBatches = 2;

    const Mina::Tokenizer::ParquetCorpusIngestor ingestor;
    const Mina::Tokenizer::ParquetIngestResult firstRun = ingestor.Run(interruptedConfig);

    AssertTrue(firstRun.interrupted, "First ingest run should stop early to exercise resume.");
    AssertTrue(std::filesystem::exists(firstRun.progressPath), "Progress file should exist after interrupted run.");
    const std::string interruptedProgress = ReadFile(firstRun.progressPath);
    AssertTrue(interruptedProgress.find("\"status\": \"interrupted\"") != std::string::npos,
        "Interrupted progress should record interrupted status.");

    Mina::Tokenizer::ParquetIngestConfig resumeConfig;
    resumeConfig.parquetRoot = datasetRoot;
    resumeConfig.outputRoot = outputRoot;
    resumeConfig.batchSizeRows = 1;
    resumeConfig.shardSizeBytes = 64;
    resumeConfig.resume = true;

    const Mina::Tokenizer::ParquetIngestResult resumedRun = ingestor.Run(resumeConfig);
    AssertTrue(resumedRun.completed, "Resumed ingest should finish cleanly.");
    AssertTrue(resumedRun.resumed, "Second ingest run should resume from saved progress.");
    AssertTrue(resumedRun.completedFileCount == 2, "Expected two valid Parquet files to complete.");
    AssertTrue(resumedRun.skippedFileCount == 1, "Expected one bad Parquet file to be skipped.");
    AssertTrue(std::filesystem::exists(resumedRun.manifestPath), "Ingest manifest should be written.");
    AssertTrue(std::filesystem::exists(resumedRun.reportPath), "Ingest report should be written.");
    AssertTrue(std::filesystem::exists(resumedRun.logPath), "Ingest log should be written.");
    AssertTrue(resumedRun.outputShards.size() >= 2, "Small shard size should force multiple corpus shards.");

    const std::string legacy = Mina::Tokenizer::kLegacyEnglishNormalizerName;
    const std::vector<std::string> expectedLines = {
        Mina::Tokenizer::NormalizeForTokenizer(" First sample from raw text. ", legacy),
        Mina::Tokenizer::NormalizeForTokenizer("Second sample from raw text.", legacy),
        Mina::Tokenizer::NormalizeForTokenizer("Third sample from raw text.", legacy),
        Mina::Tokenizer::NormalizeForTokenizer("Fourth sample from raw text.", legacy),
        Mina::Tokenizer::NormalizeForTokenizer("Nested content one.", legacy),
        Mina::Tokenizer::NormalizeForTokenizer("Nested content two.", legacy)
    };
    AssertTrue(expectedLines.front() == "First sample from raw text.",
        "Parquet ingestion should keep the legacy trim behaviour.");
    AssertTrue(interruptedProgress.find("\"normalizer_name\": \"english_project_v1\"") != std::string::npos,
        "Interrupted progress should record the parquet normalizer.");
    AssertTrue(CountOccurrences(ReadFile(resumedRun.progressPath), "\"normalizer_name\"") == 1,
        "Final progress should record normalizer_name exactly once.");
    AssertTrue(ReadFile(resumedRun.progressPath).find("\"normalizer_name\": \"english_project_v1\"") != std::string::npos,
        "Final progress should record the parquet normalizer.");
    const std::vector<std::string> actualLines = SplitLines(ReadAllCorpusText(outputRoot));
    AssertTrue(actualLines == expectedLines, "Resumed ingest should export each normalized sample exactly once.");

    const std::string reportText = ReadFile(resumedRun.reportPath);
    AssertTrue(reportText.find("`raw_text`") != std::string::npos, "Report should mention detected raw_text column.");
    AssertTrue(reportText.find("`content`") != std::string::npos, "Report should mention fallback content column.");
    AssertTrue(reportText.find("bad.parquet") != std::string::npos, "Report should mention skipped bad file.");

    const std::string manifestText = ReadFile(resumedRun.manifestPath);
    AssertTrue(manifestText.find("\"completed_file_count\": 2") != std::string::npos,
        "Manifest should record completed file count.");
    AssertTrue(manifestText.find("\"skipped_file_count\": 1") != std::string::npos,
        "Manifest should record skipped file count.");
    AssertTrue(manifestText.find("\"normalizer_name\": \"english_project_v1\"") != std::string::npos
            && CountOccurrences(manifestText, "\"normalizer_name\"") == 1,
        "Ingest manifest should record normalizer_name exactly once.");
    AssertTrue(reportText.find("- normalizer: `english_project_v1`") != std::string::npos,
        "Ingest report should record the normalizer.");
}

std::map<std::filesystem::path, std::string> SnapshotFiles(const std::filesystem::path& root)
{
    std::map<std::filesystem::path, std::string> snapshot;
    if (!std::filesystem::exists(root))
    {
        return snapshot;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
    {
        if (entry.is_regular_file())
        {
            snapshot[entry.path()] = ReadFile(entry.path());
        }
    }
    return snapshot;
}

template <typename Callable>
std::string ExpectThrow(Callable&& callable, const std::string& message)
{
    try
    {
        callable();
    }
    catch (const std::exception& exception)
    {
        return exception.what();
    }
    throw std::runtime_error("Expected failure did not occur: " + message);
}

void RunParquetIngestionNormalizerRefusalTest()
{
    const std::filesystem::path tempRoot = MakeTempRoot("mina_tokenizer_parquet_normalizer_test");
    const std::filesystem::path datasetRoot = tempRoot / "dataset";
    const std::filesystem::path outputRoot = tempRoot / "output";
    std::filesystem::create_directories(datasetRoot);
    WriteParquetFile(
        datasetRoot / "a.parquet",
        "raw_text",
        {"One  sample.", "Two  sample.", "Three  sample.", "Four  sample."},
        2);

    const Mina::Tokenizer::ParquetCorpusIngestor ingestor;

    // Only the legacy normalizer is allowed; refusal happens before any output is created.
    Mina::Tokenizer::ParquetIngestConfig run3Config;
    run3Config.parquetRoot = datasetRoot;
    run3Config.outputRoot = outputRoot;
    run3Config.normalizerName = Mina::Tokenizer::kStylePreservingNormalizerName;
    const std::string run3Error = ExpectThrow([&] { (void)ingestor.Run(run3Config); },
        "parquet ingestion with run3 normalizer");
    AssertTrue(run3Error.find("only 'english_project_v1' is allowed") != std::string::npos,
        "Parquet refusal should name the allowed normalizer: " + run3Error);
    AssertTrue(!std::filesystem::exists(outputRoot), "Refused parquet ingestion must not create output.");

    Mina::Tokenizer::ParquetIngestConfig config;
    config.parquetRoot = datasetRoot;
    config.outputRoot = outputRoot;
    config.batchSizeRows = 1;
    config.shardSizeBytes = 1024;
    config.maxBatches = 1;
    const Mina::Tokenizer::ParquetIngestResult interrupted = ingestor.Run(config);
    AssertTrue(interrupted.interrupted, "Normalizer refusal fixture should stop after one batch.");
    const std::string originalProgress = ReadFile(interrupted.progressPath);
    const std::string recordedKey = "\"normalizer_name\": \"english_project_v1\"";
    const std::size_t keyPosition = originalProgress.find(recordedKey);
    AssertTrue(keyPosition != std::string::npos, "Progress should record the legacy normalizer.");

    Mina::Tokenizer::ParquetIngestConfig resumeConfig = config;
    resumeConfig.maxBatches = 0;

    // Mismatched checkpoint normalizer: refused, and the shard/progress bytes are untouched (no truncation).
    std::string mismatched = originalProgress;
    mismatched.replace(keyPosition, recordedKey.size(), "\"normalizer_name\": \"run3_style_preserving_v1\"");
    WriteTextFile(interrupted.progressPath, mismatched);
    std::map<std::filesystem::path, std::string> before = SnapshotFiles(outputRoot);
    const std::string mismatchError = ExpectThrow([&] { (void)ingestor.Run(resumeConfig); },
        "resume with mismatched normalizer");
    AssertTrue(mismatchError.find("does not match the configured normalizer") != std::string::npos,
        "Mismatch refusal should explain itself: " + mismatchError);
    AssertTrue(SnapshotFiles(outputRoot) == before, "Refused resume (mismatch) must not modify any output file.");

    // Missing checkpoint normalizer (pre-integration progress format, e.g. the committed v0001 checkpoint).
    std::string missing = originalProgress;
    const std::size_t lineStart = missing.rfind('\n', keyPosition) + 1;
    const std::size_t lineEnd = missing.find('\n', keyPosition) + 1;
    missing.erase(lineStart, lineEnd - lineStart);
    AssertTrue(missing.find("normalizer_name") == std::string::npos, "Fixture should remove normalizer_name.");
    WriteTextFile(interrupted.progressPath, missing);
    before = SnapshotFiles(outputRoot);
    const std::string missingError = ExpectThrow([&] { (void)ingestor.Run(resumeConfig); },
        "resume with missing normalizer");
    AssertTrue(missingError.find("records no normalizer_name") != std::string::npos,
        "Missing-normalizer refusal should explain itself: " + missingError);
    AssertTrue(SnapshotFiles(outputRoot) == before, "Refused resume (missing) must not modify any output file.");

    // The intact checkpoint still resumes.
    WriteTextFile(interrupted.progressPath, originalProgress);
    const Mina::Tokenizer::ParquetIngestResult resumed = ingestor.Run(resumeConfig);
    AssertTrue(resumed.resumed && resumed.completed, "Intact legacy checkpoint should resume and complete.");
    AssertTrue(SplitLines(ReadAllCorpusText(outputRoot))
            == std::vector<std::string>({"One sample.", "Two sample.", "Three sample.", "Four sample."}),
        "Resumed legacy ingest should export each legacy-normalized row exactly once.");
}

// Pinned SHA-256 of BuildNormalizerRulesJson (== tokenizer-v0002-c5a9ebbf shared_tokenizer.normalizer.json).
constexpr const char* kRun3NormalizerRulesSha256 = "e4324725a2bea4a68758f7a480a7076725698c04b4b86b83228d6abb3a7d7dc3";

void RunTrainingNormalizerConfigTest()
{
    Mina::Tokenizer::TokenizerTrainingConfig config;
    AssertTrue(config.normalizerName == Mina::Tokenizer::kStylePreservingNormalizerName,
        "Training normalizer should default to run3_style_preserving_v1.");
    config.targetVocabSize = 512;

    const std::filesystem::path fixtureRoot = GetFixtureRoot();
    config.corpusTextRoot = fixtureRoot / "corpus";
    const Mina::Tokenizer::TokenizerTrainer trainer;
    const Mina::Tokenizer::TokenizerArtifacts artifacts = trainer.BuildArtifacts(
        fixtureRoot,
        fixtureRoot / "dataset",
        config);

    AssertTrue(Mina::Tokenizer::Sha256Hex(artifacts.normalizerText) == kRun3NormalizerRulesSha256,
        "Normalizer rules JSON must stay byte-identical to tokenizer-v0002 (sha256 e4324725...).");
    AssertTrue(artifacts.manifest.normalizerName == Mina::Tokenizer::kStylePreservingNormalizerName,
        "Manifest normalizer should come from the training config.");
    AssertTrue(artifacts.tokenizer.GetNormalizerName() == artifacts.manifest.normalizerName,
        "Trained tokenizer normalizer should match the manifest.");
    AssertTrue(CountOccurrences(artifacts.manifestText, "\"normalizer_name\": \"run3_style_preserving_v1\"") == 1,
        "Manifest JSON should record normalizer_name exactly once.");

    // Training semantics: the dispatcher's run3 entry equals the pre-integration 12a71ed body (BOM strip +
    // CRLF/CR -> LF via ReplaceAll), including an interior BOM, which is kept.
    const std::string bomCrlf = "\xEF\xBB\xBF" "a\r\nb\rc\xEF\xBB\xBF" "d\r\r\n";
    AssertTrue(Mina::Tokenizer::NormalizeForTokenizer(bomCrlf, config.normalizerName) == "a\nb\nc\xEF\xBB\xBF" "d\n\n",
        "Run3 training normalization must match the 12a71ed semantics.");

    Mina::Tokenizer::TokenizerTrainingConfig legacyConfig = config;
    legacyConfig.normalizerName = Mina::Tokenizer::kLegacyEnglishNormalizerName;
    const std::string buildError = ExpectThrow(
        [&] { (void)trainer.BuildArtifacts(fixtureRoot, fixtureRoot / "dataset", legacyConfig); },
        "training with a non-run3 normalizer");
    AssertTrue(buildError.find("run3_style_preserving_v1") != std::string::npos,
        "Non-run3 training refusal should name the supported normalizer: " + buildError);

    const std::filesystem::path tempRoot = MakeTempRoot("mina_tokenizer_training_normalizer_refusal");
    legacyConfig.progressRoot = tempRoot / "out";
    legacyConfig.corpusIndexPath = tempRoot / "out" / "corpus_index.tsv";
    (void)ExpectThrow([&] { (void)trainer.EnsureCorpusIndex(legacyConfig); },
        "corpus indexing with a non-run3 normalizer");
    AssertTrue(!std::filesystem::exists(legacyConfig.corpusIndexPath),
        "Refused corpus indexing must not write an index.");

    Mina::Tokenizer::TokenizerTrainingConfig unknownConfig = config;
    unknownConfig.normalizerName = "bogus_normalizer";
    (void)ExpectThrow(
        [&] { (void)trainer.BuildArtifacts(fixtureRoot, fixtureRoot / "dataset", unknownConfig); },
        "training with an unknown normalizer");
}

void RunSharedTokenizerManifestLoadTest()
{
    Mina::Tokenizer::TokenizerTrainingConfig config;
    config.targetVocabSize = 512;
    const std::filesystem::path fixtureRoot = GetFixtureRoot();
    config.corpusTextRoot = fixtureRoot / "corpus";
    const Mina::Tokenizer::TokenizerTrainer trainer;
    const Mina::Tokenizer::TokenizerArtifacts artifacts = trainer.BuildArtifacts(
        fixtureRoot,
        fixtureRoot / "dataset",
        config);

    const std::string model = artifacts.tokenizer.SerializeModel();
    const std::string modelHash = Mina::Tokenizer::Sha256Hex(model);
    const std::filesystem::path root = MakeTempRoot("mina_shared_tokenizer_manifest_load_test");
    const std::filesystem::path modelPath = root / "model_dir" / "shared_tokenizer.model";
    const std::filesystem::path adjacentManifest = root / "model_dir" / "shared_tokenizer.manifest.json";
    WriteTextFile(modelPath, model);

    auto manifestJson = [](const std::string& body) { return "{\n" + body + "\n}\n"; };
    auto expectLoadFailure = [&](const std::string& manifestText, const std::string& expectedFragment)
    {
        WriteTextFile(adjacentManifest, manifestText);
        const std::string error = ExpectThrow(
            [&] { (void)Mina::Tokenizer::SharedTokenizer::LoadFromFile(modelPath); },
            "load with manifest expecting '" + expectedFragment + "'");
        AssertTrue(error.find(expectedFragment) != std::string::npos,
            "Load failure should mention '" + expectedFragment + "': " + error);
    };

    // Missing manifest.
    const std::string missingError = ExpectThrow(
        [&] { (void)Mina::Tokenizer::SharedTokenizer::LoadFromFile(modelPath); }, "load without manifest");
    AssertTrue(missingError.find("manifest is missing") != std::string::npos, "Missing manifest should fail closed.");

    expectLoadFailure(manifestJson("  \"tokenizer_type\": \"sentencepiece_bpe_v1\""), "missing normalizer_name");
    expectLoadFailure(manifestJson("  \"normalizer_name\": \"\""), "missing normalizer_name");
    expectLoadFailure(manifestJson("  \"normalizer_name\": \"bogus_normalizer\""), "unsupported normalizer_name");
    expectLoadFailure(
        manifestJson("  \"normalizer_name\": \"english_project_v1\",\n  \"normalizer_name\": \"run3_style_preserving_v1\""),
        "normalizer_name");
    const std::string v0001Legacy =
        "  \"tokenizer_version\": \"tokenizer-v0001\",\n  \"normalizer_name\": \"english_project_v1\"";
    const std::string v0002Version = "  \"tokenizer_version\": \"tokenizer-v0002-c5a9ebbf\",\n";
    auto v0002Body = [&](const std::string& normalizer, const std::string& hashLine)
    {
        return manifestJson(v0002Version + "  \"normalizer_name\": \"" + normalizer + "\""
            + (hashLine.empty() ? std::string() : ",\n  \"hashes\": {\n    " + hashLine + "\n  }"));
    };
    expectLoadFailure(
        manifestJson(v0001Legacy + ",\n  \"tokenizer_type\": \"byte_bpe_v1\""),
        "is not a SentencePiece model");
    expectLoadFailure(
        manifestJson(v0001Legacy + ",\n  \"model_sha256\": \"" + std::string(64, '0') + "\""),
        "does not match its manifest");
    expectLoadFailure(
        manifestJson(v0001Legacy + ",\n  \"learned_vocab_size\": 32000"),
        "learned_vocab_size");
    expectLoadFailure(
        manifestJson(v0001Legacy + ",\n  \"special_token_count\": 512"),
        "special_token_count");

    // Version-specific identity rules.
    // Missing / unknown tokenizer_version.
    expectLoadFailure(manifestJson("  \"normalizer_name\": \"english_project_v1\""), "missing tokenizer_version");
    expectLoadFailure(
        manifestJson("  \"tokenizer_version\": \"tokenizer-v0003-abcdef01\",\n  \"normalizer_name\": \"english_project_v1\""),
        "unsupported tokenizer_version");
    expectLoadFailure(
        manifestJson("  \"tokenizer_version\": \"tokenizer-v0002-C5A9EBBF\",\n"
            "  \"normalizer_name\": \"run3_style_preserving_v1\",\n  \"model_sha256\": \"" + modelHash + "\""),
        "unsupported tokenizer_version");
    // v0002: missing hash.
    expectLoadFailure(v0002Body("run3_style_preserving_v1", ""), "missing model_sha256");
    // v0002: invalid hash (empty, short, uppercase, non-hex, too long) and valid-but-wrong hash.
    std::string uppercaseHash = modelHash;
    for (char& character : uppercaseHash)
    {
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    }
    AssertTrue(uppercaseHash != modelHash, "Model hash should contain hex letters for the uppercase case.");
    for (const std::string& invalidHash :
        {std::string(), modelHash.substr(0, 63), uppercaseHash, modelHash.substr(0, 63) + "g", modelHash + "0"})
    {
        expectLoadFailure(v0002Body("run3_style_preserving_v1", "\"model_sha256\": \"" + invalidHash + "\""),
            "invalid model_sha256");
    }
    expectLoadFailure(v0002Body("run3_style_preserving_v1", "\"model_sha256\": \"" + std::string(64, '0') + "\""),
        "does not match its manifest");
    // Incorrect version-specific normalizer, even with a matching hash.
    expectLoadFailure(v0002Body("english_project_v1", "\"model_sha256\": \"" + modelHash + "\""),
        "is incorrect for tokenizer_version");
    expectLoadFailure(
        manifestJson("  \"tokenizer_version\": \"tokenizer-v0001\",\n  \"normalizer_name\": \"run3_style_preserving_v1\""),
        "is incorrect for tokenizer_version");
    // v0001 with a declared but invalid hash is rejected too.
    expectLoadFailure(manifestJson(v0001Legacy + ",\n  \"model_sha256\": \"" + uppercaseHash + "\""),
        "invalid model_sha256");

    // v0001 with a declared, matching hash loads.
    WriteTextFile(adjacentManifest, manifestJson(v0001Legacy + ",\n  \"model_sha256\": \"" + modelHash + "\""));
    AssertTrue(Mina::Tokenizer::SharedTokenizer::LoadFromFile(modelPath).GetNormalizerName()
            == Mina::Tokenizer::kLegacyEnglishNormalizerName,
        "A v0001 manifest with a matching optional hash should load.");

    // Valid legacy manifest (v0001 shape: no model hash) -> legacy normalizer drives Encode.
    WriteTextFile(adjacentManifest,
        manifestJson("  \"tokenizer_type\": \"sentencepiece_bpe_v1\",\n" + v0001Legacy));
    const Mina::Tokenizer::SharedTokenizer legacyTokenizer = Mina::Tokenizer::SharedTokenizer::LoadFromFile(modelPath);
    AssertTrue(legacyTokenizer.GetNormalizerName() == Mina::Tokenizer::kLegacyEnglishNormalizerName,
        "Adjacent manifest should select the legacy normalizer.");
    const std::string styled = "Tabs\tand  spaces\r\n\r\nkept?";
    AssertTrue(legacyTokenizer.Encode(styled)
            == legacyTokenizer.EncodeNormalized(Mina::Tokenizer::NormalizeForTokenizer(styled)),
        "Encode should apply the legacy normalizer selected by the manifest.");

    // Valid run3 manifest with matching hash, at an explicit non-adjacent location.
    std::filesystem::remove(adjacentManifest);
    const std::filesystem::path explicitManifest = root / "elsewhere" / "custom.manifest.json";
    WriteTextFile(explicitManifest, manifestJson(
        "  \"tokenizer_type\": \"sentencepiece_bpe_v1\",\n" + v0002Version
        + "  \"normalizer_name\": \"run3_style_preserving_v1\",\n"
        "  \"hashes\": {\n    \"model_sha256\": \"" + modelHash + "\"\n  }"));
    const Mina::Tokenizer::SharedTokenizer run3Tokenizer =
        Mina::Tokenizer::SharedTokenizer::LoadFromFile(modelPath, explicitManifest);
    AssertTrue(run3Tokenizer.GetNormalizerName() == Mina::Tokenizer::kStylePreservingNormalizerName,
        "Explicit manifest should select the run3 normalizer.");
    AssertTrue(run3Tokenizer.Encode(styled)
            == run3Tokenizer.EncodeNormalized(Mina::Tokenizer::NormalizeStylePreserving(styled)),
        "Encode should apply the run3 normalizer selected by the manifest.");
    AssertTrue(run3Tokenizer.Encode(styled) != legacyTokenizer.Encode(styled),
        "Legacy and run3 normalizers should tokenize styled whitespace differently.");
    (void)ExpectThrow([&] { (void)Mina::Tokenizer::SharedTokenizer::LoadFromFile(modelPath); },
        "adjacent-manifest load after removing the adjacent manifest");

    // Serialized loads require an explicit, supported normalizer.
    (void)ExpectThrow([&] { (void)Mina::Tokenizer::SharedTokenizer::LoadFromString(model, ""); },
        "LoadFromString with empty normalizer");
    (void)ExpectThrow([&] { (void)Mina::Tokenizer::SharedTokenizer::LoadFromString(model, "bogus_normalizer"); },
        "LoadFromString with unknown normalizer");
    AssertTrue(Mina::Tokenizer::SharedTokenizer::LoadFromString(model, Mina::Tokenizer::kLegacyEnglishNormalizerName)
            .GetNormalizerName() == Mina::Tokenizer::kLegacyEnglishNormalizerName,
        "LoadFromString should keep the explicit normalizer.");

    // A manifest written by the training pipeline loads and round-trips its identity.
    Mina::Tokenizer::TokenizerWriteOptions writeOptions;
    writeOptions.outputRoot = root / "written";
    std::string error;
    AssertTrue(trainer.WriteArtifacts(artifacts, writeOptions, error), "Artifact write should succeed: " + error);
    const std::filesystem::path versionRoot =
        writeOptions.outputRoot / "manifests" / "tokenizer" / artifacts.manifest.tokenizerVersion;
    const Mina::Tokenizer::SharedTokenizer written =
        Mina::Tokenizer::SharedTokenizer::LoadFromFile(versionRoot / "shared_tokenizer.model");
    AssertTrue(written.GetNormalizerName() == Mina::Tokenizer::kStylePreservingNormalizerName,
        "Pipeline-written manifest should load with the run3 normalizer.");
    AssertTrue(written.Encode(styled) == artifacts.tokenizer.Encode(styled),
        "Pipeline-written model should encode identically to the in-memory tokenizer.");
}

struct GoldenCase
{
    std::string name;
    std::vector<int> ids;
};

struct GoldenFixture
{
    std::string modelSha256;
    std::vector<GoldenCase> cases;
};

std::filesystem::path GetGoldenRoot()
{
    return std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures" / "golden_token_ids";
}

GoldenFixture LoadGoldenFixture(const std::filesystem::path& path)
{
    GoldenFixture fixture;
    std::istringstream stream(ReadFile(path));
    std::string line;
    while (std::getline(stream, line))
    {
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        if (line.empty())
        {
            continue;
        }
        if (line[0] == '#')
        {
            const std::string prefix = "# model_sha256: ";
            if (line.rfind(prefix, 0) == 0)
            {
                fixture.modelSha256 = line.substr(prefix.size());
            }
            continue;
        }

        const std::size_t firstTab = line.find('\t');
        const std::size_t secondTab = line.find('\t', firstTab + 1);
        AssertTrue(firstTab != std::string::npos && secondTab != std::string::npos,
            "Malformed golden row in " + path.string() + ": " + line);
        GoldenCase goldenCase;
        goldenCase.name = line.substr(0, firstTab);
        const std::size_t count = static_cast<std::size_t>(std::stoull(line.substr(firstTab + 1, secondTab - firstTab - 1)));
        std::istringstream ids(line.substr(secondTab + 1));
        int id = 0;
        while (ids >> id)
        {
            goldenCase.ids.push_back(id);
        }
        AssertTrue(goldenCase.ids.size() == count, "Golden row count mismatch for " + goldenCase.name);
        fixture.cases.push_back(goldenCase);
    }
    AssertTrue(fixture.modelSha256.size() == 64, "Golden fixture lacks a model_sha256 header: " + path.string());
    AssertTrue(fixture.cases.size() == 14, "Golden fixture should contain 14 cases: " + path.string());
    return fixture;
}

void VerifyGoldenTokenIds(
    const std::filesystem::path& modelPath,
    const std::filesystem::path& fixturePath,
    const std::string& expectedNormalizer)
{
    const GoldenFixture fixture = LoadGoldenFixture(fixturePath);
    AssertTrue(Mina::Tokenizer::Sha256FileHex(modelPath) == fixture.modelSha256,
        "Model " + modelPath.string() + " is not the model the golden fixture was captured from.");

    const Mina::Tokenizer::SharedTokenizer tokenizer = Mina::Tokenizer::SharedTokenizer::LoadFromFile(modelPath);
    AssertTrue(tokenizer.GetNormalizerName() == expectedNormalizer,
        "Golden model manifest should select " + expectedNormalizer + ", got " + tokenizer.GetNormalizerName());

    for (const GoldenCase& goldenCase : fixture.cases)
    {
        const std::string input = ReadFile(GetGoldenRoot() / "inputs" / (goldenCase.name + ".txt"));
        const std::vector<int> actual = tokenizer.Encode(input);
        AssertTrue(actual == goldenCase.ids,
            "Golden token ids changed for " + goldenCase.name + " (" + fixturePath.filename().string() + ")");
    }
}

std::filesystem::path V0002TokenizerDirectory()
{
    const char* overrideRoot = std::getenv("MINA_TOKENIZER_V0002_DIR");
    const std::filesystem::path directory =
        (overrideRoot != nullptr && overrideRoot[0] != '\0')
            ? std::filesystem::path(overrideRoot)
            : std::filesystem::path("D:\\TokenizerRun3Output\\manifests\\tokenizer\\tokenizer-v0002-c5a9ebbf");
    AssertTrue(std::filesystem::exists(directory / "shared_tokenizer.model")
            && std::filesystem::exists(directory / "shared_tokenizer.manifest.json"),
        "tokenizer-v0002 model/manifest not found at " + directory.string()
            + " (set MINA_TOKENIZER_V0002_DIR to the directory holding shared_tokenizer.model).");
    return directory;
}

void RunGoldenTokenIdTest()
{
    // tokenizer-v0001 (committed model; manifest declares english_project_v1, no model hash).
    const std::filesystem::path repoRoot = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
    VerifyGoldenTokenIds(
        repoRoot / "manifests" / "tokenizer" / "shared_tokenizer.model",
        GetGoldenRoot() / "v0001_english_project_v1.tsv",
        Mina::Tokenizer::kLegacyEnglishNormalizerName);

    // tokenizer-v0002 (not committed; D:\ default or MINA_TOKENIZER_V0002_DIR). Fails closed when absent.
    VerifyGoldenTokenIds(
        V0002TokenizerDirectory() / "shared_tokenizer.model",
        GetGoldenRoot() / "v0002_run3_style_preserving_v1.tsv",
        Mina::Tokenizer::kStylePreservingNormalizerName);

    // Cross-pairing a model with the other version's manifest must fail closed: the v0002 manifest's
    // model_sha256 rejects the v0001 model, and the hash-less v0001 manifest's special_token_count (4)
    // rejects the v0002 model (512 special tokens).
    const std::filesystem::path v0001Manifest = repoRoot / "manifests" / "tokenizer" / "shared_tokenizer.manifest.json";
    const std::filesystem::path v0002Manifest = V0002TokenizerDirectory() / "shared_tokenizer.manifest.json";
    (void)ExpectThrow([&] { (void)Mina::Tokenizer::SharedTokenizer::LoadFromFile(
            repoRoot / "manifests" / "tokenizer" / "shared_tokenizer.model", v0002Manifest); },
        "v0001 model with v0002 manifest");
    const std::string crossError = ExpectThrow([&] { (void)Mina::Tokenizer::SharedTokenizer::LoadFromFile(
            V0002TokenizerDirectory() / "shared_tokenizer.model", v0001Manifest); },
        "v0002 model with v0001 manifest");
    AssertTrue(crossError.find("special_token_count") != std::string::npos,
        "v0002 model with v0001 manifest should fail on special_token_count: " + crossError);
}

// Optional: MINA_TOKENIZER_PIN_C5A9EBBF=1 pins every tokenizer-v0002-c5a9ebbf artifact byte-for-byte.
bool RunC5a9ebbfPinTest()
{
    const char* enabled = std::getenv("MINA_TOKENIZER_PIN_C5A9EBBF");
    if (enabled == nullptr || std::string(enabled) != "1")
    {
        return false;
    }

    const std::filesystem::path directory = V0002TokenizerDirectory();
    const std::vector<std::pair<std::string, std::string>> pinned = {
        {"shared_tokenizer.config.json", "eaf125a8921e27be3ab35b8a922cfd100826856335d12fe4eeb3cf615b93330e"},
        {"shared_tokenizer.manifest.json", "431841c8f2f896915096d45aa87da1972045b95d3ebb1e93ef3dcfe8cc8a4d5e"},
        {"shared_tokenizer.model", "d4868cc0d640115853e41f1406e3aa52ecdb45f4d4949f454f761cd695c4d718"},
        {"shared_tokenizer.normalizer.json", kRun3NormalizerRulesSha256},
        {"shared_tokenizer.special_tokens.tsv", "334c2a4c9eec9e2d051b4e41f2740cc0db348daa8ddd28fea9f64057718c56b5"},
        {"shared_tokenizer.vocab.tsv", "6d5d638bd84171c9a021264e0fc079e6aafb9e661c6d054ec8346908fc636e33"}
    };
    for (const auto& [fileName, expectedHash] : pinned)
    {
        AssertTrue(Mina::Tokenizer::Sha256FileHex(directory / fileName) == expectedHash,
            "tokenizer-v0002-c5a9ebbf artifact hash changed: " + fileName);
    }

    const std::string manifestText = ReadFile(directory / "shared_tokenizer.manifest.json");
    AssertTrue(manifestText.find("\"normalizer_name\": \"run3_style_preserving_v1\"") != std::string::npos,
        "c5a9ebbf manifest should declare run3_style_preserving_v1.");
    AssertTrue(manifestText.find("\"architectural_special_token_count\": 508") != std::string::npos,
        "c5a9ebbf manifest should declare 508 architectural tokens.");

    const Mina::Tokenizer::SharedTokenizer tokenizer =
        Mina::Tokenizer::SharedTokenizer::LoadFromFile(directory / "shared_tokenizer.model");
    AssertTrue(tokenizer.GetNormalizerName() == Mina::Tokenizer::kStylePreservingNormalizerName,
        "c5a9ebbf should load with the run3 normalizer.");
    AssertTrue(tokenizer.GetVocabSize() == 32000, "c5a9ebbf vocab size should be 32000.");

    const std::vector<std::string>& architectural = Mina::Tokenizer::GetRun3ArchitecturalTokens();
    for (std::size_t index = 0; index < architectural.size(); ++index)
    {
        const std::vector<int> encoded = tokenizer.Encode(architectural[index]);
        AssertTrue(encoded.size() == 1
                && encoded.front() == static_cast<int>(Mina::Tokenizer::RUN3_CONTROL_TOKEN_COUNT + index),
            "c5a9ebbf special token should encode atomically at its taxonomy id: " + architectural[index]);
    }
    return true;
}
}

int main()
{
    try
    {
        RunTrainingFixtureTest();
        RunRun3SpecialTokenTaxonomyTest();
        RunRun3SpecialTokenAtomicRoundTripTest();
        RunStylePreservingNormalizerTest();
        RunEncodeDecodeRoundTripTest();
        RunDeterministicArtifactTest();
        RunUnsupportedPromptExclusionTest();
        RunMissingOptionalProjectExportTest();
        RunRun3MandatoryCorpusForceIncludedTest();
        RunSupplementalCorpusAlwaysIncludedTest();
        RunCorpusIndexReuseAndInvalidationTest();
        RunParquetIngestionResumeTest();
        RunParquetIngestionNormalizerRefusalTest();
        RunTrainingNormalizerConfigTest();
        RunSharedTokenizerManifestLoadTest();
        RunGoldenTokenIdTest();
        const bool pinned = RunC5a9ebbfPinTest();
        std::cout << "tokenizer_tests: all tests passed (c5a9ebbf pin test "
                  << (pinned ? "ran" : "skipped; set MINA_TOKENIZER_PIN_C5A9EBBF=1") << ")\n";
        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
