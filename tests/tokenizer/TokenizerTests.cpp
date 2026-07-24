#include <algorithm>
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
#include "tokenizer/SpecialTokenTaxonomy.h"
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
    const std::vector<std::size_t> expectedCategoryCounts = {
        16, 25, 35, 16, 19, 23, 73, 20,
        23, 11, 28, 22, 16, 9, 92, 24
    };

    AssertTrue(categories.size() == expectedCategoryCounts.size(),
        "Run 3 taxonomy should contain sixteen categories.");
    for (std::size_t index = 0; index < categories.size(); ++index)
    {
        AssertTrue(categories[index].tokens.size() == expectedCategoryCounts[index],
            "Run 3 category count mismatch for " + categories[index].name + ".");
    }
    AssertTrue(architectural.size() == Mina::Tokenizer::RUN3_ARCHITECTURAL_TOKEN_COUNT,
        "Run 3 taxonomy should preserve all 452 architectural tokens.");
    AssertTrue(controls.size() == Mina::Tokenizer::RUN3_CONTROL_TOKEN_COUNT,
        "Run 3 tokenizer should retain four SentencePiece control tokens.");
    AssertTrue(
        Mina::Tokenizer::RUN3_TOTAL_SPECIAL_TOKEN_COUNT == 456
            && Mina::Tokenizer::RUN3_NON_SPECIAL_PIECE_BUDGET == 31544,
        "Ryan's approved Run 3 vocabulary arithmetic should be 456 special and 31,544 non-special pieces.");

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
        "All 456 Run 3 special-token strings should be distinct.");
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
        "Trained Run 3 fixture should register all 456 special tokens.");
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
    AssertTrue(decoded == Mina::Tokenizer::NormalizeForTokenizer(sample), "Tokenizer decode should round-trip normalized text.");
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
        Mina::Tokenizer::NormalizeForTokenizer(sample) == expected,
        "Run 3 normalizer should preserve stylistic punctuation, tabs, repeated newlines, and spaces.");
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

    const std::vector<std::string> expectedLines = {
        Mina::Tokenizer::NormalizeForTokenizer(" First sample from raw text. "),
        Mina::Tokenizer::NormalizeForTokenizer("Second sample from raw text."),
        Mina::Tokenizer::NormalizeForTokenizer("Third sample from raw text."),
        Mina::Tokenizer::NormalizeForTokenizer("Fourth sample from raw text."),
        Mina::Tokenizer::NormalizeForTokenizer("Nested content one."),
        Mina::Tokenizer::NormalizeForTokenizer("Nested content two.")
    };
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
        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
