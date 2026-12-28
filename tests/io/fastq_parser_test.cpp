// =============================================================================
// fq-compressor - FASTQ Parser Tests
// =============================================================================

#include "fqc/io/fastq_parser.h"

#include "fqc/common/types.h"

#include <sstream>
#include <stdexcept>
#include <streambuf>

#include <gtest/gtest.h>

namespace fqc::io::test {

TEST(FastqParserTest, ParsesValidRecord) {
    std::istringstream input("@read1 comment\nACGT\n+\nIIII\n");
    FastqParser parser(input);

    auto result = parser.readRecord();
    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());
    EXPECT_EQ((**result).id, "read1");
    EXPECT_EQ((**result).comment, " comment");
    EXPECT_EQ((**result).sequence, "ACGT");
    EXPECT_EQ((**result).quality, "IIII");
}

TEST(FastqParserTest, ReturnsNulloptAtEof) {
    std::istringstream input("@read1\nACGT\n+\nIIII\n");
    FastqParser parser(input);

    auto first = parser.readRecord();
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(first->has_value());

    auto second = parser.readRecord();
    ASSERT_TRUE(second.has_value());
    EXPECT_FALSE(second->has_value());
}

TEST(FastqParserTest, TracksLastRecordStartAfterSkippedBlankLines) {
    const std::string input = "\n\n@read1\nACGT\n+\nIIII\n\n\n@read2\nTGCA\n+\nJJJJ\n";
    std::istringstream stream(input);
    FastqParser parser(stream);

    auto first = parser.readRecord();
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(first->has_value());
    EXPECT_EQ(parser.lastRecordStartBytes(), input.find("@read1"));

    auto second = parser.readRecord();
    ASSERT_TRUE(second.has_value());
    ASSERT_TRUE(second->has_value());
    EXPECT_EQ(parser.lastRecordStartBytes(), input.find("@read2"));
}

TEST(FastqParserTest, RejectsMissingAtSign) {
    std::istringstream input("read1\nACGT\n+\nIIII\n");
    FastqParser parser(input);

    auto result = parser.readRecord();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::kFormatError);
}

TEST(FastqParserTest, RejectsQualityLengthMismatch) {
    std::istringstream input("@read1\nACGT\n+\nII\n");
    FastqParser parser(input);

    auto result = parser.readRecord();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::kFormatError);
}

TEST(FastqParserTest, RejectsNonBarePlusLine) {
    // 归档不保存 '+' 行文本；接受 "+read1" 会让解压固定输出裸 '+'，
    // 往返结果被静默改写。必须 fail-closed。
    std::istringstream input("@read1\nACGT\n+read1\nIIII\n");
    FastqParser parser(input);

    auto result = parser.readRecord();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::kFormatError);
    EXPECT_NE(result.error().message.find("bare"), std::string::npos);
}

TEST(FastqParserTest, RejectsOversizedLineWithFormatError) {
    // 行长上限把畸形/敌意输入的超长行变成干净的 kFormatError，而不是让
    // std::string 无限增长直到 bad_alloc（在 worker 线程里会 std::terminate）。
    // 序列行 100 字节，上限 32：前一条记录正常解析，超长行报错而非被当作 EOF
    // 静默截断。
    std::istringstream input("@read1\nACGT\n+\nIIII\n@read2\n" + std::string(100, 'A') + "\n+\n" +
                             std::string(100, 'I') + "\n");
    FastqParser parser(input, /*maxLineBytes=*/32);

    auto first = parser.readRecord();
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(first->has_value());

    auto second = parser.readRecord();
    ASSERT_FALSE(second.has_value());
    EXPECT_EQ(second.error().code, ErrorCode::kFormatError);
    EXPECT_NE(second.error().message.find("maximum length"), std::string::npos);
}

TEST(FastqParserTest, OversizedHeaderLineIsAlsoRejected) {
    // 上限作用于所有行（含头部行），且 bytesConsumed 记账不受影响。
    std::istringstream input("@" + std::string(64, 'x') + "\nACGT\n+\nIIII\n");
    FastqParser parser(input, /*maxLineBytes=*/32);

    auto result = parser.readRecord();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::kFormatError);
}

TEST(FastqParserTest, AcceptsUpperAndLowerCaseIupacSequenceSymbols) {
    std::istringstream input(
        "@read1\nACGTRYSWKMBDHVNacgtryswkmbdhvn\n+\n"
        "IIIIIIIIIIIIIIIIIIIIIIIIIIIIII\n");
    FastqParser parser(input);

    auto result = parser.readRecord();
    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());
    EXPECT_EQ((**result).sequence, "ACGTRYSWKMBDHVNacgtryswkmbdhvn");
}

TEST(FastqParserTest, SkipsLeadingEmptyLines) {
    std::istringstream input("\n\n@read1\nACGT\n+\nIIII\n");
    FastqParser parser(input);

    auto result = parser.readRecord();
    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());
    EXPECT_EQ((**result).id, "read1");
}

TEST(FastqParserTest, ReportsIOErrorWhenUnderlyingStreamFails) {
    // A streambuf whose underflow throws, mimicking GzipStreamBuf on corrupt gzip input.
    // iostream catches the exception and sets badbit; the parser must surface this as an
    // I/O error rather than a clean end-of-file (which would silently truncate the input).
    struct ThrowingStreamBuf : std::streambuf {
        int_type underflow() override {
            throw std::runtime_error("gzip decompression failed");
        }
    };
    ThrowingStreamBuf buf;
    std::istream stream(&buf);
    FastqParser parser(stream);

    auto result = parser.readRecord();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::kIOError);
}

// BUG-1 regression: a header ending in exactly one trailing space must not
// drop that space on round trip. The comment field stores everything from the
// first separator space (inclusive), so "@r1 " keeps its trailing space.
TEST(FastqParserTest, PreservesTrailingSeparatorInComment) {
    std::istringstream input("@r1 \nACGT\n+\nIIII\n");
    FastqParser parser(input);

    auto result = parser.readRecord();
    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());
    EXPECT_EQ((**result).id, "r1");
    EXPECT_EQ((**result).comment, " ");
}

// Multiple separators stay verbatim inside the comment as well.
TEST(FastqParserTest, CommentsIncludeSeparatorSpaces) {
    std::istringstream input("@r1   x\nACGT\n+\nIIII\n");
    FastqParser parser(input);

    auto result = parser.readRecord();
    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());
    EXPECT_EQ((**result).id, "r1");
    EXPECT_EQ((**result).comment, "   x");
}

// BUG-3 regression: trimTrailingCr converts a CRLF line end, so it strips
// exactly one trailing \r. A genuine trailing \r already present in the data
// is not a line-ending artifact and must survive.
TEST(FastqParserTest, StripsOnlySingleLineEndingCarriageReturn) {
    std::string line = "SEQ\r\r";
    trimTrailingCr(line);
    EXPECT_EQ(line, "SEQ\r");
}

// The final record may end without a trailing newline (EOF right after the
// quality line). That is a clean end, not truncation.
TEST(FastqParserTest, AcceptsFinalRecordWithoutTrailingNewline) {
    std::istringstream input("@read1\nACGT\n+\nIIII");
    FastqParser parser(input);

    auto result = parser.readRecord();
    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());
    EXPECT_EQ((**result).id, "read1");
    EXPECT_EQ((**result).sequence, "ACGT");
    EXPECT_EQ((**result).quality, "IIII");

    auto eof = parser.readRecord();
    ASSERT_TRUE(eof.has_value());
    EXPECT_FALSE(eof->has_value());
}

// Empty sequence (or a length-zero quality) is rejected: the parser is
// fail-closed on structurally degenerate records rather than emitting records
// that downstream encoders would reject anyway.
TEST(FastqParserTest, RejectsEmptySequenceAndQuality) {
    std::istringstream input("@read1\n\n+\n\n");
    FastqParser parser(input);

    auto result = parser.readRecord();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::kFormatError);
}

// A quality line beginning with '+' is legal (quality chars are '!'..'~'), and
// it must NOT be mistaken for the '+' separator line of a following record:
// the separator is the line immediately after the sequence, so the next record
// still parses correctly.
TEST(FastqParserTest, QualityLineStartingWithPlusIsNotAHeader) {
    std::istringstream input("@read1\nACGT\n+\n+abc\n@read2\nTGCA\n+\nJJJJ\n");
    FastqParser parser(input);

    auto first = parser.readRecord();
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(first->has_value());
    EXPECT_EQ((**first).quality, "+abc");

    auto second = parser.readRecord();
    ASSERT_TRUE(second.has_value());
    ASSERT_TRUE(second->has_value());
    EXPECT_EQ((**second).id, "read2");
}

// Paired-mode asymmetry in the other direction: the mate has MORE records
// than the primary. readRecordPair must fail loudly (kFormatError) instead of
// silently dropping the surplus mate records.
TEST(FastqParserTest, RejectsMateWithMoreRecordsThanPrimary) {
    std::istringstream primary("@r1/1\nACGT\n+\nIIII\n");
    std::istringstream mate("@r1/2\nTGCA\n+\nJJJJ\n@r2/2\nACGT\n+\nJJJJ\n");
    FastqParser primaryParser(primary);
    FastqParser mateParser(mate);

    auto first = readRecordPair(primaryParser, &mateParser);
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(first->has_value());

    auto second = readRecordPair(primaryParser, &mateParser);
    ASSERT_FALSE(second.has_value());
    EXPECT_EQ(second.error().code, ErrorCode::kFormatError);
}

TEST(FastqParserTest, RejectsOversizedLineAcrossChunkBoundary) {
    // 行内容跨过内部 64 KiB 读块后仍必须在上限处失败，而不是继续追加。
    const std::string huge(70 * 1024, 'A');
    std::istringstream input("@read1\n" + huge + "\n+\n" + std::string(huge.size(), 'I') + "\n");
    FastqParser parser(input, /*maxLineBytes=*/68 * 1024);

    auto result = parser.readRecord();

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::kFormatError);
    EXPECT_NE(result.error().message.find("maximum length"), std::string::npos);
}

TEST(FastqParserTest, OversizedLineAccountingIncludesDrainedBytes) {
    // 超过 64 KiB scratch 的超长行在错误路径会排空该物理行；bytesConsumed
    // 仍必须覆盖被排空字节，保持“已消费输入”语义而不是只记到触发上限的 chunk。
    const std::string sequence(80 * 1024, 'A');
    std::istringstream input("@r1\n" + sequence + "\n+\n" + std::string(sequence.size(), 'I') +
                             "\n");
    FastqParser parser(input, /*maxLineBytes=*/32);

    auto result = parser.readRecord();

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(parser.bytesConsumed(), 4U + sequence.size() + 1U);
    // ignore 必须停在该物理行的 '\n'；错误路径不能额外吃掉下一行。
    EXPECT_EQ(input.peek(), '+');
}

TEST(FastqParserTest, OversizedLineDoesNotConsumeNextLineWhenDelimiterAlreadyRead) {
    // 行内容超过上限但整行仍在第一个 64 KiB chunk 内时，'\n' 已被 getline
    // 消费；此时不能再 ignore，否则会吃掉下一物理行。
    const std::string sequence(100, 'A');
    std::istringstream input("@r1\n" + sequence + "\n+\n" + std::string(sequence.size(), 'I') +
                             "\n");
    FastqParser parser(input, /*maxLineBytes=*/32);

    auto result = parser.readRecord();

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(parser.bytesConsumed(), 4U + sequence.size() + 1U);
    EXPECT_EQ(input.peek(), '+');
}

TEST(FastqParserTest, AcceptsLongLineBelowLimitAcrossChunkBoundary) {
    // 合法长行（> 64 KiB 但 < 上限）必须被完整读入。
    const std::string sequence(70 * 1024, 'A');
    std::istringstream input("@read1\n" + sequence + "\n+\n" + std::string(sequence.size(), 'I') +
                             "\n");
    FastqParser parser(input, /*maxLineBytes=*/100 * 1024);

    auto result = parser.readRecord();

    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->has_value());
    EXPECT_EQ((*result)->sequence, sequence);
}

TEST(FastqParserTest, BufferedModeMatchesUnbufferedOnMixedRecordsAndNoTrailingNewline) {
    const std::string payload = "\r\n@r1 comment\r\nACGT\r\n+\r\nIIII\r\n\n@r2 \nTGCA\n+\nJJJJ";
    std::istringstream unbufferedStream(payload);
    std::istringstream bufferedStream(payload);
    FastqParser unbuffered(
        unbufferedStream, kDefaultMaxFastqLineBytes, LineBufferMode::kUnbuffered);
    FastqParser buffered(bufferedStream, kDefaultMaxFastqLineBytes, LineBufferMode::kBuffered);

    while (true) {
        auto expected = unbuffered.readRecord();
        auto actual = buffered.readRecord();
        ASSERT_TRUE(expected.has_value());
        ASSERT_TRUE(actual.has_value());
        EXPECT_EQ(actual->has_value(), expected->has_value());
        EXPECT_EQ(buffered.bytesConsumed(), unbuffered.bytesConsumed());
        if (!expected->has_value()) {
            break;
        }
        EXPECT_EQ(**actual, **expected);
    }
}

TEST(FastqParserTest, BufferedModeNormalizesCrlfAcrossChunkBoundary) {
    // 精确构造使 header 后的 sequence 行尾 '\r' 落在第 65536 字节（chunk 末），
    // '\n' 落在下一次 refill 的第 0 字节，验证跨块 CRLF 规范化与字节记账。
    const std::string header = "@r1\n";
    const std::size_t seqLen = kBoundedLineChunkBytes - header.size() - 1U;
    const std::string seq(seqLen, 'A');
    const std::string qual(seqLen, 'I');
    const std::string payload = header + seq + "\r\n+\r\n" + qual + "\r\n";

    std::istringstream input(payload);
    FastqParser parser(input, /*maxLineBytes=*/100 * 1024, LineBufferMode::kBuffered);

    auto record = parser.readRecord();
    ASSERT_TRUE(record.has_value()) << record.error().message;
    ASSERT_TRUE(record->has_value());
    EXPECT_EQ((*record)->sequence, seq);
    EXPECT_EQ((*record)->quality, qual);
    EXPECT_EQ(parser.bytesConsumed(), payload.size());

    auto eof = parser.readRecord();
    ASSERT_TRUE(eof.has_value());
    EXPECT_FALSE(eof->has_value());
}

TEST(FastqParserTest, BufferedModeOversizedLineDrainsExactBytesAndStopsBeforeNextLine) {
    // 跨 64 KiB 缓冲边界的超长行在 buffered 模式下同样准确排空当前物理行，
    // 字节记账精确，且下一次 readLine 从下一物理行开头继续。
    const std::string sequence(80 * 1024, 'A');
    const std::string payload =
        "@r1\n" + sequence + "\n+\n" + std::string(sequence.size(), 'I') + "\n";
    std::istringstream input(payload);
    BoundedLineReader reader(input, /*maxLineBytes=*/32, LineBufferMode::kBuffered);

    std::string line;
    const auto first = reader.readLine(line);
    EXPECT_EQ(first.status, BoundedLineStatus::kLine);
    EXPECT_EQ(line, "@r1");
    EXPECT_EQ(first.rawBytes, 4U);

    const auto second = reader.readLine(line);
    EXPECT_EQ(second.status, BoundedLineStatus::kTooLong);
    EXPECT_EQ(second.rawBytes, sequence.size() + 1U);

    const auto third = reader.readLine(line);
    EXPECT_EQ(third.status, BoundedLineStatus::kLine);
    EXPECT_EQ(line, "+");
    EXPECT_EQ(third.rawBytes, 2U);
}

TEST(FastqParserTest, BufferedModeReportsIOErrorWhenMidReadUnderflowThrows) {
    // 前缀短于 64 KiB 时，stream_.read 在同一次批量读取内触发下一次 underflow()
    // 抛错置 badbit；buffered 模式必须立即 fail-closed 报 kIOError，不能折叠成 EOF。
    struct PrefixThenThrowBuf : std::streambuf {
        explicit PrefixThenThrowBuf(std::string prefix) : data_(std::move(prefix)) {}

        int_type underflow() override {
            if (!served_) {
                served_ = true;
                setg(data_.data(), data_.data(), data_.data() + data_.size());
                return traits_type::to_int_type(*gptr());
            }
            throw std::runtime_error("simulated mid-stream I/O error");
        }

        std::string data_;
        bool served_ = false;
    };

    PrefixThenThrowBuf buf("@r1\nACGT\n+\nIIII\n");
    std::istream stream(&buf);
    FastqParser parser(stream, kDefaultMaxFastqLineBytes, LineBufferMode::kBuffered);

    auto first = parser.readRecord();
    ASSERT_FALSE(first.has_value());
    EXPECT_EQ(first.error().code, ErrorCode::kIOError);
}

TEST(FastqParserTest, BufferedModeReportsIOErrorAfterFullChunkRead) {
    // 模拟 gzip 跨块后损坏：首个 64 KiB 完整读块正常产出记录，下一次 refill
    // 触发底层抛错置 badbit；buffered 模式在耗尽首块后必须返回 kIOError 而非 EOF。
    struct ChunkThenThrowBuf : std::streambuf {
        explicit ChunkThenThrowBuf(std::string chunk) : data_(std::move(chunk)) {}

        int_type underflow() override {
            if (!served_) {
                served_ = true;
                setg(data_.data(), data_.data(), data_.data() + data_.size());
                return traits_type::to_int_type(*gptr());
            }
            throw std::runtime_error("simulated second-chunk I/O error");
        }

        std::string data_;
        bool served_ = false;
    };

    // 恰好填满 64 KiB 的整数条合法记录（每条 16 字节，4096 条 = 65536 字节）。
    const std::string oneRecord = "@r1\nACGT\n+\nIIII\n";
    constexpr std::size_t kCount = kBoundedLineChunkBytes / 16U;
    std::string fullChunk;
    fullChunk.reserve(kBoundedLineChunkBytes);
    for (std::size_t i = 0; i < kCount; ++i) {
        fullChunk += oneRecord;
    }
    ASSERT_EQ(fullChunk.size(), kBoundedLineChunkBytes);

    ChunkThenThrowBuf buf(std::move(fullChunk));
    std::istream stream(&buf);
    FastqParser parser(stream, kDefaultMaxFastqLineBytes, LineBufferMode::kBuffered);

    for (std::size_t i = 0; i < kCount; ++i) {
        auto record = parser.readRecord();
        ASSERT_TRUE(record.has_value()) << "at record " << i;
        ASSERT_TRUE(record->has_value()) << "at record " << i;
    }

    auto next = parser.readRecord();
    ASSERT_FALSE(next.has_value());
    EXPECT_EQ(next.error().code, ErrorCode::kIOError);
}

}  // namespace fqc::io::test
