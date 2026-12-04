#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "tokenizer/SharedTokenizer.h"
#include "tokenizer/TokenBinaryIO.h"
#include "tokenizer/TokenConversionPipeline.h"

namespace
{
void AssertTrue(bool condition, const std::string& message)
{
    if (!condition)
    {
        throw std::runtime_error(message);
    }
}

std::filesystem::path TempRoot(const std::string& name)
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / name;
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root);
    return root;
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

std::string ReadTextFile(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open())
    {
        throw std::runtime_error("Unable to read file: " + path.string());
    }

    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

std::vector<std::uint16_t> ReadTokenFile(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open())
    {
        throw std::runtime_error("Unable to read token file: " + path.string());
    }

    std::vector<std::uint16_t> values;
    unsigned char bytes[2] = {};
    while (stream.read(reinterpret_cast<char*>(bytes), sizeof(bytes)))
    {
        values.push_back(static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(bytes[0])
            | (static_cast<std::uint16_t>(bytes[1]) << 8U)));
    }

    return values;
}

void RunExplicitLittleEndianSerializationTest()
{
    const std::array<unsigned char, 2> bytes =
        Mina::Tokenizer::TokenIdLittleEndianBytes(0x1234U);
    AssertTrue(bytes[0] == 0x34U && bytes[1] == 0x12U,
        "Token ID 0x1234 must serialize as explicit little-endian bytes 34 12.");

    std::ostringstream stream(std::ios::binary);
    Mina::Tokenizer::WriteTokenIdLittleEndian(stream, 0x1234U);
    const std::string raw = stream.str();
    AssertTrue(raw.size() == 2
        && static_cast<unsigned char>(raw[0]) == 0x34U
        && static_cast<unsigned char>(raw[1]) == 0x12U,
        "Little-endian stream writer hex dump should be 34 12.");
}

Mina::Tokenizer::TokenConversionConfig BuildFixtureConfig(const std::filesystem::path& root)
{
    Mina::Tokenizer::TokenConversionConfig config;
    config.inputRoot = root / "input";
    config.outputRoot = root / "output";
    config.tokenizerRoot = std::filesystem::path("C:\\MINA\\tokenizer");
    config.progressIntervalSeconds = 1;
    config.resume = true;
    config.workerCount = 2;
    return config;
}

void CreateFixtureInput(const std::filesystem::path& inputRoot)
{
    WriteTextFile(inputRoot / "b.txt", "Second file.\nWith two lines.\n");
    WriteTextFile(inputRoot / "nested" / "a.txt", "First file in lexical order.\n");
    WriteTextFile(inputRoot / "ignore.md", "Not eligible.\n");
}

void RunDeterministicOrderingAndUint16ValidationTest()
{
    const std::filesystem::path root = TempRoot("mina_token_conversion_ordering_test");
    const Mina::Tokenizer::TokenConversionConfig config = BuildFixtureConfig(root);
    CreateFixtureInput(config.inputRoot);

    const Mina::Tokenizer::TokenConversionPipeline pipeline;
    const Mina::Tokenizer::TokenConversionResult result = pipeline.Run(config);
    AssertTrue(result.completed, "Fixture conversion should complete.");
    AssertTrue(result.totalFilesDiscovered == 2, "Only .txt fixture inputs should be discovered.");

    const std::string orderedFilesText = ReadTextFile(result.orderedFilesPath);
    std::istringstream orderedStream(orderedFilesText);
    std::string headerLine;
    std::string firstEntry;
    std::string secondEntry;
    std::getline(orderedStream, headerLine);
    std::getline(orderedStream, firstEntry);
    std::getline(orderedStream, secondEntry);
    AssertTrue(firstEntry.find("b.txt") != std::string::npos && secondEntry.find("nested/a.txt") != std::string::npos,
        "Ordered file manifest should be lexically sorted by relative path.");

    const Mina::Tokenizer::SharedTokenizer tokenizer =
        Mina::Tokenizer::SharedTokenizer::LoadFromFile(
            std::filesystem::path("C:\\MINA\\tokenizer") / "manifests" / "tokenizer" / "shared_tokenizer.model");

    const std::vector<int> expectedFirst = tokenizer.Encode("First file in lexical order.");
    const std::vector<std::uint16_t> actualFirst =
        ReadTokenFile(config.outputRoot / "tokens" / "nested" / "a.tokens.bin");
    AssertTrue(actualFirst.size() == expectedFirst.size(), "Token file should preserve token count.");
    for (std::size_t index = 0; index < actualFirst.size(); ++index)
    {
        AssertTrue(actualFirst[index] == static_cast<std::uint16_t>(expectedFirst[index]),
            "Token file should store the tokenizer ids as uint16 values.");
    }

    AssertTrue(!std::filesystem::exists(config.outputRoot / "tokens" / "nested" / "a.tokens.bin.tmp"),
        "Successful conversion should not leave a temp token file behind.");
}

void RunResumeAndPartialCleanupTest()
{
    const std::filesystem::path root = TempRoot("mina_token_conversion_resume_test");
    Mina::Tokenizer::TokenConversionConfig firstConfig = BuildFixtureConfig(root);
    CreateFixtureInput(firstConfig.inputRoot);
    firstConfig.maxFilesPerRun = 1;

    const Mina::Tokenizer::TokenConversionPipeline pipeline;
    const Mina::Tokenizer::TokenConversionResult firstRun = pipeline.Run(firstConfig);
    AssertTrue(firstRun.interrupted, "First run should stop early to exercise resume.");
    AssertTrue(firstRun.completedFileCount == 1, "First run should complete exactly one file.");

    WriteTextFile(firstConfig.outputRoot / "tokens" / "nested" / "a.tokens.bin", "bad");
    WriteTextFile(firstConfig.outputRoot / "tokens" / "nested" / "a.tokens.bin.tmp", "stale");

    Mina::Tokenizer::TokenConversionConfig resumeConfig = BuildFixtureConfig(root);
    const Mina::Tokenizer::TokenConversionResult resumedRun = pipeline.Run(resumeConfig);
    AssertTrue(resumedRun.resumed, "Second run should resume from the saved progress file.");
    AssertTrue(resumedRun.completed, "Resumed run should finish cleanly.");
    AssertTrue(resumedRun.completedFileCount == 2, "Resume should finish the remaining file.");

    const std::filesystem::path finalPath = resumeConfig.outputRoot / "tokens" / "nested" / "a.tokens.bin";
    const std::uint64_t finalSize = std::filesystem::file_size(finalPath);
    AssertTrue(finalSize > 3, "Resume should replace the stale partial output with real token data.");
    AssertTrue(!std::filesystem::exists(resumeConfig.outputRoot / "tokens" / "nested" / "a.tokens.bin.tmp"),
        "Resume should delete stale temp token output before rewriting the file.");
}

void RunTokenizerVersionConsistencyCheckTest()
{
    const std::filesystem::path root = TempRoot("mina_token_conversion_version_test");
    const Mina::Tokenizer::TokenConversionConfig config = BuildFixtureConfig(root);
    CreateFixtureInput(config.inputRoot);

    const Mina::Tokenizer::TokenConversionPipeline pipeline;
    const Mina::Tokenizer::TokenConversionResult initialRun = pipeline.Run(config);
    AssertTrue(initialRun.completed, "Initial run should complete before tampering.");

    std::string progressText = ReadTextFile(config.outputRoot / "progress.json");
    const std::size_t keyPosition = progressText.find("\"tokenizer_version\":");
    AssertTrue(keyPosition != std::string::npos, "Progress file should contain tokenizer version metadata.");
    const std::size_t firstQuote = progressText.find('"', keyPosition + 20);
    const std::size_t secondQuote = progressText.find('"', firstQuote + 1);
    progressText.replace(firstQuote + 1, secondQuote - firstQuote - 1, "tampered-version");
    WriteTextFile(config.outputRoot / "progress.json", progressText);

    bool threw = false;
    try
    {
        const Mina::Tokenizer::TokenConversionResult ignored = pipeline.Run(config);
        static_cast<void>(ignored);
    }
    catch (const std::exception&)
    {
        threw = true;
    }

    AssertTrue(threw, "Resume should fail when the tokenizer version in progress.json no longer matches.");
}

void RunReportGenerationSanityTest()
{
    const std::filesystem::path root = TempRoot("mina_token_conversion_report_test");
    const Mina::Tokenizer::TokenConversionConfig config = BuildFixtureConfig(root);
    CreateFixtureInput(config.inputRoot);

    const Mina::Tokenizer::TokenConversionPipeline pipeline;
    const Mina::Tokenizer::TokenConversionResult result = pipeline.Run(config);

    const std::string report = ReadTextFile(result.reportPath);
    AssertTrue(report.find("Token Conversion Report") != std::string::npos, "Final report should be written.");
    AssertTrue(report.find("unknown-token percentage") != std::string::npos,
        "Final report should include unknown-token percentage.");
    AssertTrue(report.find("nested/a.txt") != std::string::npos, "Final report should include per-file counts.");

    const std::string manifest = ReadTextFile(result.manifestPath);
    AssertTrue(manifest.find("\"token_id_type\": \"uint16_le\"") != std::string::npos,
        "Manifest should declare the uint16 output format.");

    const std::string progress = ReadTextFile(result.progressPath);
    AssertTrue(progress.find("\"configured_worker_count\": 2") != std::string::npos,
        "Progress should record the configured parallel worker count.");
}

void RunParallelSectionConversionSanityTest()
{
    const std::filesystem::path root = TempRoot("mina_token_conversion_parallel_sections_test");
    Mina::Tokenizer::TokenConversionConfig config = BuildFixtureConfig(root);
    config.parallelizeSections = true;
    config.targetSectionCount = 20;
    config.maxFilesPerRun = 1;

    const std::string multilineSample =
        "Alpha section line one.\n"
        "Alpha section line two.\n"
        "Beta section line three.\n"
        "Gamma section line four.\n"
        "Delta section line five.\n"
        "Epsilon section line six.\n";
    WriteTextFile(config.inputRoot / "one.txt", multilineSample);
    WriteTextFile(config.inputRoot / "two.txt", "Second file to keep max-files meaningful.\n");

    const Mina::Tokenizer::TokenConversionPipeline pipeline;
    const Mina::Tokenizer::TokenConversionResult result = pipeline.Run(config);
    AssertTrue(result.interrupted, "Single-file benchmark run should stop after one file when max-files=1.");
    AssertTrue(result.completedFileCount == 1, "Parallel section mode should complete the requested single file.");

    const std::vector<std::uint16_t> actual =
        ReadTokenFile(config.outputRoot / "tokens" / "one.tokens.bin");
    
    Mina::Tokenizer::TokenConversionConfig sequentialConfig = BuildFixtureConfig(root / "sequential");
    sequentialConfig.parallelizeSections = false;
    sequentialConfig.targetSectionCount = 20;
    sequentialConfig.maxFilesPerRun = 1;
    WriteTextFile(sequentialConfig.inputRoot / "one.txt", multilineSample);
    WriteTextFile(sequentialConfig.inputRoot / "two.txt", "Second file to keep max-files meaningful.\n");
    const Mina::Tokenizer::TokenConversionResult sequentialResult = pipeline.Run(sequentialConfig);
    AssertTrue(sequentialResult.completedFileCount == 1,
        "Sequential section baseline should complete the requested benchmark file.");
    const std::vector<std::uint16_t> expected =
        ReadTokenFile(sequentialConfig.outputRoot / "tokens" / "one.tokens.bin");

    AssertTrue(actual.size() == expected.size(),
        "Parallel section mode should preserve token count versus sequential sectioned conversion.");
    for (std::size_t index = 0; index < actual.size(); ++index)
    {
        AssertTrue(actual[index] == expected[index],
            "Parallel section mode should preserve token ids versus sequential sectioned conversion.");
    }
}

// ---------------------------------------------------------------------------------------------
// Style-preserving (run3_style_preserving_v1) converter regression tests.
// ---------------------------------------------------------------------------------------------

std::filesystem::path V0002TokenizerSourceDirectory()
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

// Builds <root>/manifests/tokenizer/{model,manifest} from a source tokenizer directory, optionally rewriting
// the manifest's normalizer_name (empty replacement removes the key entirely).
std::filesystem::path BuildShimTokenizerRoot(
    const std::filesystem::path& root,
    const std::filesystem::path& sourceDirectory,
    const std::string* normalizerOverride)
{
    const std::filesystem::path shim = root / "manifests" / "tokenizer";
    std::filesystem::create_directories(shim);
    std::filesystem::copy_file(sourceDirectory / "shared_tokenizer.model", shim / "shared_tokenizer.model",
        std::filesystem::copy_options::overwrite_existing);
    std::string manifest = ReadTextFile(sourceDirectory / "shared_tokenizer.manifest.json");
    if (normalizerOverride != nullptr)
    {
        const std::size_t key = manifest.find("\"normalizer_name\"");
        AssertTrue(key != std::string::npos, "Source manifest should declare normalizer_name.");
        const std::size_t lineEnd = manifest.find('\n', key);
        if (normalizerOverride->empty())
        {
            manifest.erase(key, lineEnd - key);
        }
        else
        {
            const std::size_t firstQuote = manifest.find('"', manifest.find(':', key));
            const std::size_t secondQuote = manifest.find('"', firstQuote + 1);
            manifest.replace(firstQuote + 1, secondQuote - firstQuote - 1, *normalizerOverride);
        }
    }
    WriteTextFile(shim / "shared_tokenizer.manifest.json", manifest);
    return root;
}

std::vector<int> ToIntIds(const std::vector<std::uint16_t>& values)
{
    return std::vector<int>(values.begin(), values.end());
}

struct StyleFixture
{
    std::string name;
    std::string raw;
};

std::vector<StyleFixture> StylePreservingFixtures()
{
    const std::string bom = "\xEF\xBB\xBF";
    std::vector<StyleFixture> fixtures;
    fixtures.push_back({"python_nested",
        "class Outer:\n"
        "    def method(self, values):\n"
        "        for value in values:\n"
        "            if value:\n"
        "                yield value  # four levels\n"
        "\n"
        "\n"
        "def main():\n"
        "    return [x for x in Outer().method([1, 0, 2])]\n"});
    fixtures.push_back({"tabs_and_spaces",
        "\tleading tab\n\t\tdouble tab\ninner\ttab\tcolumns\n  two  spaces   three    four\n"
        "mixed \t \tspace-tab\n"});
    fixtures.push_back({"blank_and_trailing",
        "trailing spaces   \ntrailing tab\t\n\n\n\nafter three blank lines\n   \n\t\nend  "});
    fixtures.push_back({"unicode_punctuation",
        "\xE2\x80\x9C" "curly double" "\xE2\x80\x9D" " and " "\xE2\x80\x98" "single" "\xE2\x80\x99"
        " en" "\xE2\x80\x93" "dash em" "\xE2\x80\x94" "dash ellipsis" "\xE2\x80\xA6"
        " nbsp" "\xC2\xA0" "x caf" "\xC3\xA9" " " "\xF0\x9F\x99\x82" "\n"});
    fixtures.push_back({"crlf_and_cr",
        bom + "first line\r\n    indented crlf  \r\n\r\nlone cr\rnext\r\r\nend crlf\r\n"});
    fixtures.push_back({"bom_only_at_start",
        bom + "starts with bom\nmiddle " + bom + "bom stays\n" + bom + "line-start bom stays\n"});
    fixtures.push_back({"no_final_newline", "    indented\nlast line without newline"});
    fixtures.push_back({"final_lone_cr", "line\rlast\r"});
    fixtures.push_back({"only_newlines", "\n\n\n"});

    std::string sections;
    for (int index = 0; index < 23; ++index)
    {
        if (index % 5 == 0)
        {
            sections += "\n";
        }
        sections += std::string(static_cast<std::size_t>((index % 4) * 4), ' ');
        sections += "section line " + std::to_string(index) + ((index % 3 == 0) ? "  " : "") + "\n";
    }
    fixtures.push_back({"section_boundaries", sections});
    return fixtures;
}

void RunStylePreservingNormalizerUnitTest()
{
    using Mina::Tokenizer::NormalizeStylePreserving;
    const std::string bom = "\xEF\xBB\xBF";
    AssertTrue(NormalizeStylePreserving(bom + "a") == "a", "Leading BOM should be stripped.");
    AssertTrue(NormalizeStylePreserving(bom + bom + "a") == bom + "a", "Only one leading BOM should be stripped.");
    AssertTrue(NormalizeStylePreserving("a" + bom + "b") == "a" + bom + "b", "Interior BOM must be preserved.");
    AssertTrue(NormalizeStylePreserving("a\r\nb\rc\r\r\nd\n") == "a\nb\nc\n\nd\n", "CRLF/CR should become LF.");
    const std::string preserved =
        "  x\t\ty   \n\n\n  \t\n\xE2\x80\x9Cq\xE2\x80\x9D \xE2\x80\x94 \xE2\x80\xA6\n";
    AssertTrue(NormalizeStylePreserving(preserved) == preserved, "Everything except BOM/CR must be preserved.");
    AssertTrue(Mina::Tokenizer::NormalizeForTokenizer(preserved, "run3_style_preserving_v1") == preserved,
        "Dispatch should route run3_style_preserving_v1 to the style-preserving normalizer.");

    const std::string legacySample = "\t  Hello\xE2\x80\x94world  \xE2\x80\x9Cq\xE2\x80\x9D \n\n  next   line\t";
    AssertTrue(Mina::Tokenizer::NormalizeForTokenizer(legacySample)
            == "Hello - world \"q\"\nnext line",
        "Legacy english_project_v1 normalizer output must stay frozen.");
    AssertTrue(Mina::Tokenizer::NormalizeForTokenizer(legacySample, "english_project_v1")
            == Mina::Tokenizer::NormalizeForTokenizer(legacySample),
        "Dispatch should route english_project_v1 to the legacy normalizer.");

    bool threw = false;
    try
    {
        static_cast<void>(Mina::Tokenizer::NormalizeForTokenizer("x", "made_up_normalizer"));
    }
    catch (const std::exception&)
    {
        threw = true;
    }
    AssertTrue(threw, "Unknown normalizer names must fail closed.");
}

struct ConversionMode
{
    std::string label;
    bool parallelizeSections = false;
    std::size_t targetSectionCount = 20;
    std::size_t workerCount = 1;
};

std::vector<ConversionMode> AllConversionModes()
{
    return {
        {"files-w1-s20", false, 20, 1},
        {"files-w4-s20", false, 20, 4},
        {"files-w2-s1", false, 1, 2},
        {"files-w2-s3", false, 3, 2},
        {"sections-w1-s1", true, 1, 1},
        {"sections-w4-s3", true, 3, 4},
        {"sections-w4-s7", true, 7, 4},
        {"sections-w2-s20", true, 20, 2},
    };
}

void RunStylePreservingRoundTripAllModesTest()
{
    const std::filesystem::path root = TempRoot("mina_token_conversion_style_preserving_test");
    const std::filesystem::path tokenizerRoot =
        BuildShimTokenizerRoot(root / "tokroot", V0002TokenizerSourceDirectory(), nullptr);
    const Mina::Tokenizer::SharedTokenizer tokenizer =
        Mina::Tokenizer::SharedTokenizer::LoadFromFile(tokenizerRoot / "manifests" / "tokenizer" / "shared_tokenizer.model");

    const std::vector<StyleFixture> fixtures = StylePreservingFixtures();
    const Mina::Tokenizer::TokenConversionPipeline pipeline;
    for (const ConversionMode& mode : AllConversionModes())
    {
        Mina::Tokenizer::TokenConversionConfig config;
        config.inputRoot = root / mode.label / "input";
        config.outputRoot = root / mode.label / "output";
        config.tokenizerRoot = tokenizerRoot;
        config.progressIntervalSeconds = 1;
        config.resume = false;
        config.parallelizeSections = mode.parallelizeSections;
        config.targetSectionCount = mode.targetSectionCount;
        config.workerCount = mode.workerCount;
        for (const StyleFixture& fixture : fixtures)
        {
            WriteTextFile(config.inputRoot / (fixture.name + ".txt"), fixture.raw);
        }

        const Mina::Tokenizer::TokenConversionResult result = pipeline.Run(config);
        AssertTrue(result.completed && result.failedFileCount == 0, mode.label + ": conversion should complete.");
        AssertTrue(result.normalizerName == "run3_style_preserving_v1",
            mode.label + ": result should report the manifest normalizer.");
        AssertTrue(ReadTextFile(result.manifestPath).find("\"normalizer_name\": \"run3_style_preserving_v1\"")
                != std::string::npos,
            mode.label + ": token manifest should record the normalizer.");
        const std::vector<std::pair<std::filesystem::path, std::string>> normalizerRecords = {
            {result.progressPath, "\"normalizer_name\""},
            {result.manifestPath, "\"normalizer_name\""},
            {result.reportPath, "- normalizer: `run3_style_preserving_v1`"}};
        for (const auto& [recordPath, needle] : normalizerRecords)
        {
            const std::string text = ReadTextFile(recordPath);
            std::size_t occurrences = 0;
            for (std::size_t position = text.find(needle); position != std::string::npos;
                 position = text.find(needle, position + 1))
            {
                ++occurrences;
            }
            AssertTrue(occurrences == 1,
                mode.label + ": " + recordPath.filename().string() + " should record the normalizer exactly once.");
        }
        AssertTrue(ReadTextFile(result.fileRecordsPath).find("output_sha256") != std::string::npos,
            mode.label + ": file records should keep the v0002 SHA-256 columns.");

        for (const StyleFixture& fixture : fixtures)
        {
            const std::string expected = Mina::Tokenizer::NormalizeStylePreserving(fixture.raw);
            const std::vector<int> actual =
                ToIntIds(ReadTokenFile(config.outputRoot / "tokens" / (fixture.name + ".tokens.bin")));
            const std::string decoded = tokenizer.Decode(actual);
            AssertTrue(decoded == expected,
                mode.label + "/" + fixture.name + ": decode(converter tokens) must equal the style-preserving input.");
            AssertTrue(actual == tokenizer.EncodeNormalized(expected),
                mode.label + "/" + fixture.name + ": converter ids must equal a whole-file encode.");
        }
    }
}

void RunLegacyNormalizerCompatibilityTest()
{
    // tokenizer-v0001 (english_project_v1) must keep the historical per-line collapse and no final newline.
    const std::filesystem::path root = TempRoot("mina_token_conversion_legacy_compat_test");
    Mina::Tokenizer::TokenConversionConfig config = BuildFixtureConfig(root);
    config.resume = false;
    config.targetSectionCount = 1;
    const std::string raw = "  indented\tline  \n\n\xE2\x80\x9Cquoted\xE2\x80\x9D  text\r\nlast\n";
    WriteTextFile(config.inputRoot / "legacy.txt", raw);

    const Mina::Tokenizer::TokenConversionPipeline pipeline;
    const Mina::Tokenizer::TokenConversionResult result = pipeline.Run(config);
    AssertTrue(result.completed, "Legacy conversion should complete.");
    AssertTrue(result.normalizerName == "english_project_v1", "Legacy tokenizer should keep english_project_v1.");

    std::istringstream lines(raw);
    std::string line;
    std::string joined;
    bool first = true;
    while (std::getline(lines, line))
    {
        if (!first)
        {
            joined.push_back('\n');
        }
        joined += Mina::Tokenizer::NormalizeForTokenizer(line);
        first = false;
    }
    AssertTrue(joined == "indented line\n\n\"quoted\" text\nlast", "Legacy per-line expectation sanity check.");

    const Mina::Tokenizer::SharedTokenizer tokenizer =
        Mina::Tokenizer::SharedTokenizer::LoadFromFile(config.tokenizerRoot / "manifests" / "tokenizer" / "shared_tokenizer.model");
    const std::vector<int> actual = ToIntIds(ReadTokenFile(config.outputRoot / "tokens" / "legacy.tokens.bin"));
    AssertTrue(actual == tokenizer.EncodeNormalized(joined), "Legacy converter ids must be unchanged.");
}

void ExpectConversionThrows(const Mina::Tokenizer::TokenConversionConfig& config, const std::string& message)
{
    bool threw = false;
    try
    {
        const Mina::Tokenizer::TokenConversionPipeline pipeline;
        static_cast<void>(pipeline.Run(config));
    }
    catch (const std::exception&)
    {
        threw = true;
    }
    AssertTrue(threw, message);
}

void RunNormalizerFailClosedTest()
{
    const std::filesystem::path root = TempRoot("mina_token_conversion_normalizer_fail_closed_test");
    const std::filesystem::path v0002 = V0002TokenizerSourceDirectory();

    const std::string unknown = "made_up_normalizer";
    Mina::Tokenizer::TokenConversionConfig config;
    config.inputRoot = root / "input";
    config.progressIntervalSeconds = 1;
    config.workerCount = 1;
    WriteTextFile(config.inputRoot / "a.txt", "  x\n");

    config.tokenizerRoot = BuildShimTokenizerRoot(root / "unknown", v0002, &unknown);
    config.outputRoot = root / "out-unknown";
    ExpectConversionThrows(config, "Unknown normalizer_name in the tokenizer manifest must fail closed.");

    const std::string removed;
    config.tokenizerRoot = BuildShimTokenizerRoot(root / "missing", v0002, &removed);
    config.outputRoot = root / "out-missing";
    ExpectConversionThrows(config, "Missing normalizer_name in the tokenizer manifest must fail closed.");

    // A progress file without normalizer_name (written by a pre-fix converter) must not be resumed.
    config.tokenizerRoot = BuildShimTokenizerRoot(root / "good", v0002, nullptr);
    config.outputRoot = root / "out-resume";
    config.resume = true;
    const Mina::Tokenizer::TokenConversionPipeline pipeline;
    AssertTrue(pipeline.Run(config).completed, "Baseline style-preserving run should complete.");
    std::string progress = ReadTextFile(config.outputRoot / "progress.json");
    const std::size_t key = progress.find("  \"normalizer_name\"");
    AssertTrue(key != std::string::npos, "progress.json should record normalizer_name.");
    progress.erase(key, progress.find('\n', key) + 1 - key);
    WriteTextFile(config.outputRoot / "progress.json", progress);
    ExpectConversionThrows(config, "Resume must fail when progress.json lacks the matching normalizer_name.");
}

// Replaces the first `"key": "value"` string value in a manifest; a null replacement removes the whole line.
std::string RewriteManifestString(std::string manifest, const std::string& key, const std::string* replacement)
{
    const std::size_t keyPosition = manifest.find("\"" + key + "\"");
    AssertTrue(keyPosition != std::string::npos, "Source manifest should declare " + key + ".");
    if (replacement == nullptr)
    {
        const std::size_t lineStart = manifest.rfind('\n', keyPosition) + 1;
        manifest.erase(lineStart, manifest.find('\n', keyPosition) + 1 - lineStart);
        return manifest;
    }
    const std::size_t firstQuote = manifest.find('"', manifest.find(':', keyPosition));
    const std::size_t secondQuote = manifest.find('"', firstQuote + 1);
    manifest.replace(firstQuote + 1, secondQuote - firstQuote - 1, *replacement);
    return manifest;
}

// Manifest identity (tokenizer_version / version-specific normalizer / model_sha256) is enforced by the
// converter before any output is written.
void RunManifestIdentityFailClosedTest()
{
    const std::filesystem::path root = TempRoot("mina_token_conversion_manifest_identity_test");
    const std::filesystem::path v0002 = V0002TokenizerSourceDirectory();
    const std::filesystem::path v0001 = BuildFixtureConfig(root).tokenizerRoot / "manifests" / "tokenizer";
    const std::string v0002Manifest = ReadTextFile(v0002 / "shared_tokenizer.manifest.json");
    const std::string v0001Manifest = ReadTextFile(v0001 / "shared_tokenizer.manifest.json");
    AssertTrue(v0001Manifest.find("\"model_sha256\"") == std::string::npos,
        "The tokenizer-v0001 fixture manifest is expected to be hash-less.");

    Mina::Tokenizer::TokenConversionConfig config;
    config.inputRoot = root / "input";
    config.progressIntervalSeconds = 1;
    config.workerCount = 1;
    config.resume = false;
    WriteTextFile(config.inputRoot / "a.txt", "Tabs\tand  spaces\n");

    int caseIndex = 0;
    auto expectRejected = [&](const std::filesystem::path& source, const std::string& manifest,
                              const std::string& expectedFragment)
    {
        const std::string name = "case" + std::to_string(caseIndex++);
        const std::filesystem::path shim = root / name / "manifests" / "tokenizer";
        std::filesystem::create_directories(shim);
        std::filesystem::copy_file(source / "shared_tokenizer.model", shim / "shared_tokenizer.model",
            std::filesystem::copy_options::overwrite_existing);
        WriteTextFile(shim / "shared_tokenizer.manifest.json", manifest);
        config.tokenizerRoot = root / name;
        config.outputRoot = root / ("out-" + name);
        std::string error;
        try
        {
            const Mina::Tokenizer::TokenConversionPipeline pipeline;
            static_cast<void>(pipeline.Run(config));
        }
        catch (const std::exception& exception)
        {
            error = exception.what();
        }
        AssertTrue(!error.empty(), "Converter must reject manifest expecting '" + expectedFragment + "'.");
        AssertTrue(error.find(expectedFragment) != std::string::npos,
            "Converter rejection should mention '" + expectedFragment + "': " + error);
        AssertTrue(!std::filesystem::exists(config.outputRoot / "progress.json"),
            "Rejected manifest must not produce a progress file.");
    };

    const std::string english = "english_project_v1";
    const std::string run3 = "run3_style_preserving_v1";
    const std::string uppercaseHash = "D4868CC0D640115853E41F1406E3AA52ECDB45F4D4949F454F761CD695C4D718";
    const std::string shortHash = "d4868cc0";
    const std::string nonHex = std::string(63, 'a') + "g";
    const std::string emptyHash;
    const std::string wrongHash(64, '0');
    const std::string unknownVersion = "tokenizer-v0003-abcdef01";

    expectRejected(v0002, RewriteManifestString(v0002Manifest, "model_sha256", nullptr), "missing model_sha256");
    expectRejected(v0002, RewriteManifestString(v0002Manifest, "model_sha256", &emptyHash), "invalid model_sha256");
    expectRejected(v0002, RewriteManifestString(v0002Manifest, "model_sha256", &uppercaseHash), "invalid model_sha256");
    expectRejected(v0002, RewriteManifestString(v0002Manifest, "model_sha256", &shortHash), "invalid model_sha256");
    expectRejected(v0002, RewriteManifestString(v0002Manifest, "model_sha256", &nonHex), "invalid model_sha256");
    expectRejected(v0002, RewriteManifestString(v0002Manifest, "model_sha256", &wrongHash), "does not match");
    expectRejected(v0002, RewriteManifestString(v0002Manifest, "normalizer_name", &english),
        "is incorrect for tokenizer_version");
    expectRejected(v0001, RewriteManifestString(v0001Manifest, "normalizer_name", &run3),
        "is incorrect for tokenizer_version");
    expectRejected(v0002, RewriteManifestString(v0002Manifest, "tokenizer_version", nullptr),
        "missing tokenizer_version");
    expectRejected(v0002, RewriteManifestString(v0002Manifest, "tokenizer_version", &unknownVersion),
        "unsupported tokenizer_version");

    // Intact v0002 manifest and hash-less v0001 manifest both convert.
    const Mina::Tokenizer::TokenConversionPipeline pipeline;
    config.tokenizerRoot = BuildShimTokenizerRoot(root / "good-v0002", v0002, nullptr);
    config.outputRoot = root / "out-good-v0002";
    const Mina::Tokenizer::TokenConversionResult v0002Result = pipeline.Run(config);
    AssertTrue(v0002Result.completed && v0002Result.normalizerName == run3, "Intact v0002 manifest should convert.");
    config.tokenizerRoot = BuildShimTokenizerRoot(root / "good-v0001", v0001, nullptr);
    config.outputRoot = root / "out-good-v0001";
    const Mina::Tokenizer::TokenConversionResult v0001Result = pipeline.Run(config);
    AssertTrue(v0001Result.completed && v0001Result.normalizerName == english,
        "Hash-less v0001 manifest should still convert.");
}
}

int main()
{
    try
    {
        RunExplicitLittleEndianSerializationTest();
        RunDeterministicOrderingAndUint16ValidationTest();
        RunResumeAndPartialCleanupTest();
        RunTokenizerVersionConsistencyCheckTest();
        RunReportGenerationSanityTest();
        RunParallelSectionConversionSanityTest();
        RunStylePreservingNormalizerUnitTest();
        RunLegacyNormalizerCompatibilityTest();
        RunStylePreservingRoundTripAllModesTest();
        RunNormalizerFailClosedTest();
        RunManifestIdentityFailClosedTest();
        std::cout << "token_conversion_tests: all tests passed\n";
        return 0;
    }
    catch (const std::exception& exception)
    {
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
