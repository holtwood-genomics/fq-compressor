#include "fqc/commands/archive_engine.h"

#include "fqc/commands/profile.h"

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "support.h"

#include <gtest/gtest.h>

namespace fqc::commands::test {

namespace {

constexpr std::string_view kShortFastq =
    "@short_1 1:N:0:ACGT\nACGTNacgt\n+\n!#IJKLMNO\n"
    "@short_2 2:N:0:TGCA\nTGCARYSWK\n+\nJKLMNOPQR\n";

[[nodiscard]] auto makeShortFastq(int recordCount) -> std::string {
    std::string input;
    input.reserve(static_cast<std::size_t>(recordCount) * 320);
    for (int i = 0; i < recordCount; ++i) {
        input += "@read" + std::to_string(i) + "\n";
        input += std::string(150, 'A') + "\n+\n";
        input += std::string(150, 'I') + "\n";
    }
    return input;
}

[[nodiscard]] auto profileOf(std::string_view id,
                             std::string_view comment,
                             std::size_t bases) -> Result<format::DatasetProfile> {
    return detectProfile(std::vector{ReadRecord{
        std::string(id), std::string(comment), std::string(bases, 'A'), std::string(bases, 'I')}});
}

class ArchiveEngineTest : public ::testing::Test {
protected:
    fqc::test::TempDir temp_;
};

}  // namespace

TEST_F(ArchiveEngineTest, CompressesAndDecompressesCanonicalFastq) {
    temp_.writeFile("reads.fastq", kShortFastq);
    ArchiveEngine engine;

    auto compressed = engine.compress({.inputPath = temp_.path() / "reads.fastq",
                                       .matePath = {},
                                       .outputPath = temp_.path() / "reads.fqc",
                                       .profile = format::DatasetProfile::kIllumina,
                                       .memoryLimitBytes = 64 * 1024 * 1024,
                                       .targetFrameBytes = 64,
                                       .forceOverwrite = true});
    ASSERT_TRUE(compressed) << compressed.error().message;
    EXPECT_EQ(compressed->recordCount, 2U);
    EXPECT_GE(compressed->frameCount, 1U);

    auto decompressed = engine.decompress({.inputPath = temp_.path() / "reads.fqc",
                                           .outputPath = temp_.path() / "restored.fastq",
                                           .memoryLimitBytes = 64 * 1024 * 1024,
                                           .forceOverwrite = true});
    ASSERT_TRUE(decompressed);
    EXPECT_EQ(temp_.readFile("restored.fastq"), kShortFastq);

    auto verified = engine.verify(temp_.path() / "reads.fqc", 64 * 1024 * 1024);
    ASSERT_TRUE(verified);
    EXPECT_EQ(verified->recordCount, 2U);
}

TEST_F(ArchiveEngineTest, DecoderWorkerOverridePreservesRoundTrip) {
    temp_.writeFile("reads.fastq", kShortFastq);
    ArchiveEngine engine;

    auto compressed = engine.compress({.inputPath = temp_.path() / "reads.fastq",
                                       .matePath = {},
                                       .outputPath = temp_.path() / "reads.fqc",
                                       .profile = format::DatasetProfile::kIllumina,
                                       .memoryLimitBytes = 64 * 1024 * 1024,
                                       .targetFrameBytes = 1,
                                       .forceOverwrite = true});
    ASSERT_TRUE(compressed) << compressed.error().message;
    EXPECT_GE(compressed->frameCount, 2U);

    auto decompressed = engine.decompress({.inputPath = temp_.path() / "reads.fqc",
                                           .outputPath = temp_.path() / "restored-2.fastq",
                                           .memoryLimitBytes = 64 * 1024 * 1024,
                                           .decoderWorkers = 2,
                                           .forceOverwrite = true});
    ASSERT_TRUE(decompressed) << decompressed.error().message;
    EXPECT_EQ(temp_.readFile("restored-2.fastq"), kShortFastq);

    auto verified = engine.verify(temp_.path() / "reads.fqc", 64 * 1024 * 1024, 2);
    ASSERT_TRUE(verified) << verified.error().message;
    EXPECT_EQ(verified->recordCount, compressed->recordCount);
}

TEST_F(ArchiveEngineTest, InterleavesPairedFilesAndKeepsPairsAtomic) {
    temp_.writeFile("r1.fastq", "@pair/1\nACGT\n+\nIIII\n");
    temp_.writeFile("r2.fastq", "@pair/2\nTGCA\n+\nJJJJ\n");
    ArchiveEngine engine;

    auto compressed = engine.compress({.inputPath = temp_.path() / "r1.fastq",
                                       .matePath = temp_.path() / "r2.fastq",
                                       .outputPath = temp_.path() / "paired.fqc",
                                       .profile = format::DatasetProfile::kIllumina,
                                       .memoryLimitBytes = 64 * 1024 * 1024,
                                       .targetFrameBytes = 1,
                                       .forceOverwrite = true});
    ASSERT_TRUE(compressed);
    EXPECT_TRUE(compressed->paired);
    EXPECT_EQ(compressed->recordCount, 2U);

    auto decompressed = engine.decompress({.inputPath = temp_.path() / "paired.fqc",
                                           .outputPath = temp_.path() / "paired.fastq",
                                           .memoryLimitBytes = 64 * 1024 * 1024,
                                           .forceOverwrite = true});
    ASSERT_TRUE(decompressed);
    EXPECT_EQ(temp_.readFile("paired.fastq"), "@pair/1\nACGT\n+\nIIII\n@pair/2\nTGCA\n+\nJJJJ\n");
}

TEST_F(ArchiveEngineTest, RejectsOutputAliasingInputThroughLexicalDot) {
    // inputPath == outputPath 的词法比较会被 "./" 绕过；即使 --force，同文件
    // 输入/输出也必须在打开输入前就失败，不能进入临时输出发布流程。
    temp_.writeFile("reads.fastq", kShortFastq);
    ArchiveEngine engine;

    auto result = engine.compress({.inputPath = temp_.path() / "reads.fastq",
                                   .matePath = {},
                                   .outputPath = temp_.path() / "." / "reads.fastq",
                                   .profile = format::DatasetProfile::kIllumina,
                                   .memoryLimitBytes = 64 * 1024 * 1024,
                                   .forceOverwrite = true});

    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::kUsageError);
    EXPECT_EQ(temp_.readFile("reads.fastq"), kShortFastq);
}

TEST_F(ArchiveEngineTest, RejectsOutputSymlinkToInput) {
    temp_.writeFile("reads.fastq", kShortFastq);
    const auto outputAlias = temp_.path() / "reads-alias.fqc";
    std::filesystem::create_symlink(temp_.path() / "reads.fastq", outputAlias);
    ArchiveEngine engine;

    auto result = engine.compress({.inputPath = temp_.path() / "reads.fastq",
                                   .matePath = {},
                                   .outputPath = outputAlias,
                                   .profile = format::DatasetProfile::kIllumina,
                                   .memoryLimitBytes = 64 * 1024 * 1024,
                                   .forceOverwrite = true});

    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::kUsageError);
    EXPECT_EQ(temp_.readFile("reads.fastq"), kShortFastq);
}

TEST_F(ArchiveEngineTest, RejectsOutputHardLinkToPairedMate) {
    // paired 模式的 mate 也是输入。硬链接让 outputPath 与 matePath 词法不同但
    // 指向同一 inode；--force 下若漏检，发布会替换 mate 输入。
    temp_.writeFile("r1.fastq", "@pair/1\nACGT\n+\nIIII\n");
    temp_.writeFile("r2.fastq", "@pair/2\nTGCA\n+\nJJJJ\n");
    const auto outputAlias = temp_.path() / "mate-alias.fastq";
    std::filesystem::create_hard_link(temp_.path() / "r2.fastq", outputAlias);
    ArchiveEngine engine;

    auto result = engine.compress({.inputPath = temp_.path() / "r1.fastq",
                                   .matePath = temp_.path() / "r2.fastq",
                                   .outputPath = outputAlias,
                                   .profile = format::DatasetProfile::kIllumina,
                                   .memoryLimitBytes = 64 * 1024 * 1024,
                                   .forceOverwrite = true});

    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::kUsageError);
    EXPECT_EQ(temp_.readFile("r2.fastq"), "@pair/2\nTGCA\n+\nJJJJ\n");
}

TEST_F(ArchiveEngineTest, DetectsShortReadsAsIllumina) {
    ASSERT_EQ(profileOf("read", "", 4).value(), format::DatasetProfile::kIllumina);
}

TEST_F(ArchiveEngineTest, DetectsNativeOntHeader) {
    ASSERT_EQ(profileOf("abc", "runid=123 ch=7", 2'000).value(), format::DatasetProfile::kOnt);
}

TEST_F(ArchiveEngineTest, DetectsPacBioHifiHeader) {
    ASSERT_EQ(profileOf("m64011_220101_010101/42/ccs", "", 2'000).value(),
              format::DatasetProfile::kPacBioHiFi);
}

TEST_F(ArchiveEngineTest, DetectsPacBioClrHeader) {
    ASSERT_EQ(profileOf("m64011_220101_010101/42/0_2000", "", 2'000).value(),
              format::DatasetProfile::kPacBioClr);
}

TEST_F(ArchiveEngineTest, RejectsUnmarkedLongReads) {
    auto ambiguous = profileOf("unknown", "", 2'000);
    ASSERT_FALSE(ambiguous);
    EXPECT_EQ(ambiguous.error().code, ErrorCode::kUsageError);
}

TEST_F(ArchiveEngineTest, DetectsEnaLongReadAccessionAsOnt) {
    ASSERT_EQ(profileOf("DRR171398.1", "1/1", 16'340).value(), format::DatasetProfile::kOnt);
    ASSERT_EQ(profileOf("ERR1234567.1", "1/1", 2'000).value(), format::DatasetProfile::kOnt);
}

TEST_F(ArchiveEngineTest, KeepsShortEnaAccessionAsIllumina) {
    ASSERT_EQ(profileOf("SRR2962693.1", "1/1", 126).value(), format::DatasetProfile::kIllumina);
}

TEST_F(ArchiveEngineTest, PrefersHifiMarkerOverEnaAccession) {
    ASSERT_EQ(profileOf("SRR2962693.1", "/ccs", 2'000).value(),
              format::DatasetProfile::kPacBioHiFi);
}

TEST_F(ArchiveEngineTest, RejectsPairedCountMismatchAndTinyMemoryLimit) {
    temp_.writeFile("r1.fastq", "@a/1\nACGT\n+\nIIII\n@b/1\nACGT\n+\nIIII\n");
    temp_.writeFile("r2.fastq", "@a/2\nTGCA\n+\nJJJJ\n");
    ArchiveEngine engine;

    auto mismatch = engine.compress({.inputPath = temp_.path() / "r1.fastq",
                                     .matePath = temp_.path() / "r2.fastq",
                                     .outputPath = temp_.path() / "bad.fqc",
                                     .profile = format::DatasetProfile::kIllumina,
                                     .memoryLimitBytes = 64 * 1024 * 1024,
                                     .forceOverwrite = true});
    ASSERT_FALSE(mismatch);
    EXPECT_EQ(mismatch.error().code, ErrorCode::kFormatError);

    auto tinyMemory = engine.compress({.inputPath = temp_.path() / "r1.fastq",
                                       .matePath = {},
                                       .outputPath = temp_.path() / "tiny.fqc",
                                       .profile = format::DatasetProfile::kIllumina,
                                       .memoryLimitBytes = 1024,
                                       .forceOverwrite = true});
    ASSERT_FALSE(tinyMemory);
    EXPECT_EQ(tinyMemory.error().code, ErrorCode::kUsageError);
}

// BUG-1 regression: a header ending in exactly one trailing space must
// round-trip byte-identically (lossless constraint), not silently drop it.
TEST_F(ArchiveEngineTest, RoundTripsHeaderWithTrailingSpaceByteIdentically) {
    const std::string input = "@r1 \nACGT\n+\nIIII\n@r2 x\nTGCA\n+\nJJJJ\n";
    temp_.writeFile("ts.fastq", input);
    ArchiveEngine engine;

    auto compressed = engine.compress({.inputPath = temp_.path() / "ts.fastq",
                                       .matePath = {},
                                       .outputPath = temp_.path() / "ts.fqc",
                                       .profile = format::DatasetProfile::kIllumina,
                                       .memoryLimitBytes = 64 * 1024 * 1024,
                                       .forceOverwrite = true});
    ASSERT_TRUE(compressed) << compressed.error().message;

    auto decompressed = engine.decompress({.inputPath = temp_.path() / "ts.fqc",
                                           .outputPath = temp_.path() / "ts.out.fastq",
                                           .memoryLimitBytes = 64 * 1024 * 1024,
                                           .forceOverwrite = true});
    ASSERT_TRUE(decompressed) << decompressed.error().message;
    EXPECT_EQ(temp_.readFile("ts.out.fastq"), input);
}

// The 64 MiB sample budget stops the profile sample before EOF (auto profile).
// The sample boundary must not consume a record and then discard it: the
// pipeline resumes at the last record actually retained. This input is large
// enough to cross the held-bytes sample budget with 150 bp records.
TEST_F(ArchiveEngineTest, SampleBoundaryPreservesAllRecordsAt64MiB) {
    constexpr int kRecordCount = 20'000;
    const std::string input = makeShortFastq(kRecordCount);
    temp_.writeFile("sample-boundary.fastq", input);

    ArchiveEngine engine;
    auto compressed = engine.compress({.inputPath = temp_.path() / "sample-boundary.fastq",
                                       .matePath = {},
                                       .outputPath = temp_.path() / "sample-boundary.fqc",
                                       .profile = std::nullopt,
                                       .memoryLimitBytes = 64 * 1024 * 1024,
                                       .forceOverwrite = true});
    ASSERT_TRUE(compressed) << compressed.error().message;
    EXPECT_EQ(compressed->profile, format::DatasetProfile::kIllumina);
    EXPECT_EQ(compressed->recordCount, static_cast<std::uint64_t>(kRecordCount));

    auto decompressed = engine.decompress({.inputPath = temp_.path() / "sample-boundary.fqc",
                                           .outputPath = temp_.path() / "sample-boundary.out.fastq",
                                           .memoryLimitBytes = 64 * 1024 * 1024,
                                           .forceOverwrite = true});
    ASSERT_TRUE(decompressed) << decompressed.error().message;
    EXPECT_EQ(temp_.readFile("sample-boundary.out.fastq"), input);
}

// 64 MiB is low enough that the frame budget binds. K=1 must frame exactly
// like the sequential reader both with an explicit profile (sampling skipped)
// and in auto mode (sampling enabled); otherwise --parse-workers 0/1 archives
// diverge even though both cover the same records.
TEST_F(ArchiveEngineTest, SequentialAndSingleParserFrameIdenticallyAt64MiB) {
    constexpr int kRecordCount = 20'000;
    temp_.writeFile("k0-k1.fastq", makeShortFastq(kRecordCount));

    ArchiveEngine engine;
    for (const std::optional<format::DatasetProfile> profile :
         {std::optional<format::DatasetProfile>{format::DatasetProfile::kIllumina},
          std::optional<format::DatasetProfile>{std::nullopt}}) {
        const std::string tag = profile.has_value() ? "explicit" : "auto";
        for (const std::size_t parseWorkers : {std::size_t{0}, std::size_t{1}}) {
            const auto output = "k0-k1-" + tag + "-" + std::to_string(parseWorkers) + ".fqc";
            auto compressed = engine.compress({.inputPath = temp_.path() / "k0-k1.fastq",
                                               .matePath = {},
                                               .outputPath = temp_.path() / output,
                                               .profile = profile,
                                               .memoryLimitBytes = 64 * 1024 * 1024,
                                               .parseWorkers = parseWorkers,
                                               .forceOverwrite = true});
            ASSERT_TRUE(compressed) << compressed.error().message;
            EXPECT_EQ(compressed->recordCount, static_cast<std::uint64_t>(kRecordCount));
        }
        EXPECT_EQ(temp_.readFile("k0-k1-" + tag + "-0.fqc"),
                  temp_.readFile("k0-k1-" + tag + "-1.fqc"))
            << tag;
    }
}

// BUG-1 regression: genuine trailing \r inside sequence/quality must survive
// (only the single CRLF line-ending \r is stripped).
TEST_F(ArchiveEngineTest, RejectsGenuineTrailingCarriageReturnsLoudly) {
    // "SEQ\r\r\n": the last \r pairs with \n (CRLF line ending, stripped);
    // the first is NOT a line-ending artifact. The archive format rejects \r
    // inside sequence/quality (fail-closed), so the parser keeping one \r must
    // make encode fail loudly instead of silently stripping both and
    // round-tripping different data.
    const std::string input = "@r1\nSEQ\r\r\n+\nIII\r\r\n";
    temp_.writeFile("cr.fastq", input);

    ArchiveEngine engine;
    auto compressed = engine.compress({.inputPath = temp_.path() / "cr.fastq",
                                       .matePath = {},
                                       .outputPath = temp_.path() / "cr.fqc",
                                       .profile = format::DatasetProfile::kIllumina,
                                       .memoryLimitBytes = 64 * 1024 * 1024,
                                       .forceOverwrite = true});
    ASSERT_FALSE(compressed);
    EXPECT_EQ(compressed.error().code, ErrorCode::kUsageError);
}

// Unsupported compression formats (bzip2/xz/zstd) must fail closed: even
// though the magic is recognized, the engine rejects them rather than
// misinterpreting the compressed bytes as FASTQ.
TEST_F(ArchiveEngineTest, RejectsUnsupportedCompressionFormatsFailClosed) {
    // magic 字节序列按实际长度构造（含 \x00，C 字符串语义的 strlen 会截断，
    // 必须用显式长度）；detectCompressionFormat 只认前几个 magic 字节。
    const std::string bzip2("BZh91AY&SY\x1a\x00\x00\x00", 13);
    const std::string zstd("\x28\xb5\x2f\xfd\x00\x00\x00\x00", 8);
    const std::string xz("\xfd\x37\x7a\x58\x5a\x00", 6);
    temp_.writeFile("input.bz2", bzip2);
    temp_.writeFile("input.zst", zstd);
    temp_.writeFile("input.xz", xz);

    ArchiveEngine engine;
    for (const char* name : {"input.bz2", "input.zst", "input.xz"}) {
        auto result = engine.compress({.inputPath = temp_.path() / name,
                                       .matePath = {},
                                       .outputPath = temp_.path() / (std::string(name) + ".fqc"),
                                       .profile = format::DatasetProfile::kIllumina,
                                       .memoryLimitBytes = 64 * 1024 * 1024,
                                       .forceOverwrite = true});
        ASSERT_FALSE(result) << name;
        EXPECT_EQ(result.error().code, ErrorCode::kIOError) << name;
    }
}

// A mate file that ends while the primary still has records is caught before
// any output archive is created (fail-closed, nothing partial left behind).
TEST_F(ArchiveEngineTest, RejectsPrimaryLongerThanMateWithoutOutput) {
    temp_.writeFile("r1.fastq", "@a/1\nACGT\n+\nIIII\n@b/1\nTGCA\n+\nIIII\n");
    temp_.writeFile("r2.fastq", "@a/2\nTGCA\n+\nJJJJ\n");

    ArchiveEngine engine;
    auto result = engine.compress({.inputPath = temp_.path() / "r1.fastq",
                                   .matePath = temp_.path() / "r2.fastq",
                                   .outputPath = temp_.path() / "mismatch.fqc",
                                   .profile = format::DatasetProfile::kIllumina,
                                   .memoryLimitBytes = 64 * 1024 * 1024,
                                   .forceOverwrite = true});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::kFormatError);
    EXPECT_FALSE(std::filesystem::exists(temp_.path() / "mismatch.fqc"));
}

// gzip-compressed input via a file path (not stdin) must be read transparently
// end to end; the input file itself is never the output target.
TEST_F(ArchiveEngineTest, CompressesGzipFileInputTransparently) {
    temp_.writeFile("reads.fastq", kShortFastq);
    // 压缩输入副本为 .gz 文件。CLI 二进制调用 gzip；测试直接构造 gzip 数据太重，
    // 这里用一个已知的 gzip 头 + 存储块的最小 gzip 流是不可靠的，因此调用系统
    // gzip（与 compressed_stream_test 相同的依赖）。
    // 但为保持测试环境独立性，这里用 archive 无关的最小 gzip 生成：
    // 直接调用系统 gzip 命令。
    const auto gzipPath = temp_.path() / "reads.fastq.gz";
    const auto gzipCmd =
        "gzip -c " + (temp_.path() / "reads.fastq").string() + " > " + gzipPath.string();
    ASSERT_EQ(std::system(gzipCmd.c_str()), 0) << "system gzip failed";

    ArchiveEngine engine;
    auto compressed = engine.compress({.inputPath = gzipPath,
                                       .matePath = {},
                                       .outputPath = temp_.path() / "gzip.fqc",
                                       .profile = format::DatasetProfile::kIllumina,
                                       .memoryLimitBytes = 64 * 1024 * 1024,
                                       .forceOverwrite = true});
    ASSERT_TRUE(compressed) << compressed.error().message;
    EXPECT_EQ(compressed->recordCount, 2U);

    auto decompressed = engine.decompress({.inputPath = temp_.path() / "gzip.fqc",
                                           .outputPath = temp_.path() / "restored.fastq",
                                           .memoryLimitBytes = 64 * 1024 * 1024,
                                           .forceOverwrite = true});
    ASSERT_TRUE(decompressed);
    EXPECT_EQ(temp_.readFile("restored.fastq"), kShortFastq);
}

// verify is a pure reader: on a corrupt archive it fails without creating or
// touching any output file.
TEST_F(ArchiveEngineTest, VerifyFailsWithoutWritingOutput) {
    temp_.writeFile("reads.fastq", kShortFastq);
    ArchiveEngine engine;
    auto compressed = engine.compress({.inputPath = temp_.path() / "reads.fastq",
                                       .matePath = {},
                                       .outputPath = temp_.path() / "reads.fqc",
                                       .profile = format::DatasetProfile::kIllumina,
                                       .memoryLimitBytes = 64 * 1024 * 1024,
                                       .forceOverwrite = true});
    ASSERT_TRUE(compressed);

    // 篡改 payload 区（全局头 32 字节之后），使校验和/解码失败。
    auto bytes = temp_.readFile("reads.fqc");
    bytes[32] ^= 0x01;
    temp_.writeFile("tampered.fqc", bytes);

    auto verified = engine.verify(temp_.path() / "tampered.fqc", 64 * 1024 * 1024);
    EXPECT_FALSE(verified);
}

TEST_F(ArchiveEngineTest, DerivesFastqLineCapFromMemoryAndReaderFanout) {
    constexpr std::size_t kMiB = 1024 * 1024;
    EXPECT_EQ(maxFastqLineBytesFor(64 * kMiB, 4), 48 * kMiB / 64);
    EXPECT_EQ(maxFastqLineBytesFor(64 * kMiB, 2), 48 * kMiB / 32);
    EXPECT_EQ(maxFastqLineBytesFor(64 * kMiB, 1), 48 * kMiB / 16);
    EXPECT_EQ(maxFastqLineBytesFor(16ULL * 1024 * kMiB, 4), io::kDefaultMaxFastqLineBytes);
    EXPECT_LE(maxFastqLineBytesFor(64 * kMiB, 64), maxFastqLineBytesFor(64 * kMiB, 4));
}

TEST_F(ArchiveEngineTest, RejectsLineAboveMemoryDerivedCapDuringAutoSampling) {
    const auto cap = maxFastqLineBytesFor(64 * 1024 * 1024, 4);
    std::string input =
        "@long\n" + std::string(cap + 1, 'A') + "\n+\n" + std::string(cap + 1, 'I') + "\n";
    temp_.writeFile("long.fastq", input);

    ArchiveEngine engine;
    auto result = engine.compress({.inputPath = temp_.path() / "long.fastq",
                                   .matePath = {},
                                   .outputPath = temp_.path() / "long.fqc",
                                   .profile = std::nullopt,
                                   .memoryLimitBytes = 64 * 1024 * 1024,
                                   .parseWorkers = 4,
                                   .forceOverwrite = true});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::kFormatError);
    EXPECT_NE(result.error().message.find("exceeds maximum length"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(temp_.path() / "long.fqc"));
}

TEST_F(ArchiveEngineTest, RejectsLineAboveMemoryDerivedCapInParallelWorker) {
    const auto cap = maxFastqLineBytesFor(64 * 1024 * 1024, 4);
    std::string input =
        "@long\n" + std::string(cap + 1, 'A') + "\n+\n" + std::string(cap + 1, 'I') + "\n";
    temp_.writeFile("long.fastq", input);

    ArchiveEngine engine;
    auto result = engine.compress({.inputPath = temp_.path() / "long.fastq",
                                   .matePath = {},
                                   .outputPath = temp_.path() / "long.fqc",
                                   .profile = format::DatasetProfile::kIllumina,
                                   .memoryLimitBytes = 64 * 1024 * 1024,
                                   .parseWorkers = 4,
                                   .forceOverwrite = true});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::kFormatError);
    EXPECT_NE(result.error().message.find("exceeds maximum length"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(temp_.path() / "long.fqc"));
}

TEST_F(ArchiveEngineTest, RejectsPairedLineAboveTwoReaderMemoryCap) {
    // 双端锁步同时持有 primary 与 mate 两个 FastqParser；64 MiB 下按 2 个活跃
    // reader 推导的单行上限（1.5 MiB）严格低于单 reader 上限（3 MiB）。
    const auto pairedCap = maxFastqLineBytesFor(64 * 1024 * 1024, 2);
    const auto singleCap = maxFastqLineBytesFor(64 * 1024 * 1024, 1);
    ASSERT_LT(pairedCap + 1, singleCap);

    const std::string mateLong = "@pair/2\n" + std::string(pairedCap + 1, 'A') + "\n+\n" +
        std::string(pairedCap + 1, 'I') + "\n";
    temp_.writeFile("r1.fastq", "@pair/1\nACGT\n+\nIIII\n");
    temp_.writeFile("r2.fastq", mateLong);

    ArchiveEngine engine;
    auto result = engine.compress({.inputPath = temp_.path() / "r1.fastq",
                                   .matePath = temp_.path() / "r2.fastq",
                                   .outputPath = temp_.path() / "paired-long.fqc",
                                   .profile = format::DatasetProfile::kIllumina,
                                   .memoryLimitBytes = 64 * 1024 * 1024,
                                   .forceOverwrite = true});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, ErrorCode::kFormatError);
    EXPECT_NE(result.error().message.find("exceeds maximum length"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(temp_.path() / "paired-long.fqc"));
}

TEST_F(ArchiveEngineTest, ParallelParseDoesNotDuplicateRecordAcrossBlankLineBoundary) {
    // 33 B 输入在 K=2 时 step=17：r0 在偏移 16 结束，空行占偏移 16，
    // r1 header 从偏移 17（也就是 worker 0 的 chunkEnd）开始。所有权必须按
    // 空行后的真实 header 起点判定，不能用上一条记录的结束位置代理。
    const std::string input = "@r0\nACGT\n+\nIIII\n\n@r1\nTGCA\n+\nJJJJ\n";
    const std::string canonical = "@r0\nACGT\n+\nIIII\n@r1\nTGCA\n+\nJJJJ\n";
    ASSERT_EQ(input.size(), 33U);
    ASSERT_EQ(input[16], '\n');
    ASSERT_EQ(input[17], '@');
    temp_.writeFile("blank-boundary.fastq", input);

    ArchiveEngine engine;
    auto compressed = engine.compress({.inputPath = temp_.path() / "blank-boundary.fastq",
                                       .matePath = {},
                                       .outputPath = temp_.path() / "blank-boundary.fqc",
                                       .profile = format::DatasetProfile::kIllumina,
                                       .memoryLimitBytes = 64 * 1024 * 1024,
                                       .parseWorkers = 2,
                                       .forceOverwrite = true});
    ASSERT_TRUE(compressed) << compressed.error().message;
    EXPECT_EQ(compressed->recordCount, 2U);

    auto decompressed = engine.decompress({.inputPath = temp_.path() / "blank-boundary.fqc",
                                           .outputPath = temp_.path() / "blank-boundary.out.fastq",
                                           .memoryLimitBytes = 64 * 1024 * 1024,
                                           .forceOverwrite = true});
    ASSERT_TRUE(decompressed) << decompressed.error().message;
    EXPECT_EQ(temp_.readFile("blank-boundary.out.fastq"), canonical);
}

TEST_F(ArchiveEngineTest, ExplicitProfileSkipsSamplingAndCompressesLongReads) {
    // 未标注平台的 2 kbp 长读在 auto 下因特征模糊会被拒绝；显式指定 profile 时
    // 直接跳过主线程采样并走并行解析路径，round-trip 保持逐字节一致。
    std::string input;
    for (int i = 0; i < 64; ++i) {
        input += "@long_" + std::to_string(i) + "\n";
        input += std::string(2000, 'A') + "\n+\n";
        input += std::string(2000, 'I') + "\n";
    }
    temp_.writeFile("unmarked-long.fastq", input);

    ArchiveEngine engine;
    auto autoResult = engine.compress({.inputPath = temp_.path() / "unmarked-long.fastq",
                                       .matePath = {},
                                       .outputPath = temp_.path() / "auto.fqc",
                                       .profile = std::nullopt,
                                       .memoryLimitBytes = 64 * 1024 * 1024,
                                       .parseWorkers = 4,
                                       .forceOverwrite = true});
    ASSERT_FALSE(autoResult);
    EXPECT_EQ(autoResult.error().code, ErrorCode::kUsageError);

    auto explicitResult = engine.compress({.inputPath = temp_.path() / "unmarked-long.fastq",
                                           .matePath = {},
                                           .outputPath = temp_.path() / "explicit.fqc",
                                           .profile = format::DatasetProfile::kOnt,
                                           .memoryLimitBytes = 64 * 1024 * 1024,
                                           .parseWorkers = 4,
                                           .forceOverwrite = true});
    ASSERT_TRUE(explicitResult) << explicitResult.error().message;
    EXPECT_EQ(explicitResult->profile, format::DatasetProfile::kOnt);
    EXPECT_EQ(explicitResult->recordCount, 64U);

    auto decompressed = engine.decompress({.inputPath = temp_.path() / "explicit.fqc",
                                           .outputPath = temp_.path() / "explicit.out.fastq",
                                           .memoryLimitBytes = 64 * 1024 * 1024,
                                           .forceOverwrite = true});
    ASSERT_TRUE(decompressed) << decompressed.error().message;
    EXPECT_EQ(temp_.readFile("explicit.out.fastq"), input);
}

}  // namespace fqc::commands::test
