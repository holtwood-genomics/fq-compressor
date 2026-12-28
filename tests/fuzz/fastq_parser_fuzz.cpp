// =============================================================================
// fq-compressor - libFuzzer harness: FASTQ parser + single-record encode
// =============================================================================
// Fuzz 目标：FastqParser::readRecord 对任意字节流的鲁棒性。解析失败/EOF 是
// 合法出口；崩溃、UB（由 ASan/UBSan 插桩捕获）才是 fuzz 要找的缺陷。每条
// 解析成功的记录再喂给 encodeFrame——parser 的结构验收与 encode 的内容校验
// 构成双层网，任何一层都不该以崩溃的方式失败。
//
// 同一输入还做并行边界对齐差分：顺序解析收集每条记录的起始偏移，再随机选一个
// 字节切分点，要求 findFirstRecordStart 返回首个 >= 切分点的记录起点（或 EOF
// 尾部 nullopt），并从该起点解析出的记录与顺序解析后缀完全一致。

#include "fqc/format/archive.h"
#include "fqc/io/fastq_parser.h"
#include "fqc/pipeline/parallel_parse_pipeline.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

// 1 MiB 行上限：与生产 parser 的 64 MiB 上限语义一致，但把单次分配峰值压进
// libFuzzer 默认 -rss_limit，保证 fuzz 吞吐。
constexpr std::size_t kFuzzMaxLineBytes = 1U * 1024U * 1024U;

// 差分断言独立于 NDEBUG：即便以 Release 标志构建 fuzz 目标也不会静默失效。
void fuzzCheck(bool condition) noexcept {
    if (!condition) {
        std::abort();
    }
}

[[nodiscard]] auto skipBlankLines(std::string_view input, std::size_t offset) -> std::size_t {
    while (offset < input.size()) {
        const auto newline = input.find('\n', offset);
        const auto lineEnd = newline == std::string_view::npos ? input.size() : newline;
        auto contentEnd = lineEnd;
        if (contentEnd > offset && input[contentEnd - 1] == '\r') {
            --contentEnd;
        }
        if (contentEnd != offset) {
            break;
        }
        offset = newline == std::string_view::npos ? input.size() : newline + 1;
    }
    return offset;
}

[[nodiscard]] auto pickSplitOffset(std::string_view input) -> std::size_t {
    if (input.empty()) {
        return 0;
    }
    std::uint64_t seed = input.size();
    for (std::size_t index = 0; index < std::min<std::size_t>(input.size(), 4); ++index) {
        seed = seed * 131U + static_cast<std::uint8_t>(input[index]);
    }
    for (std::size_t index = input.size() > 4 ? input.size() - 4 : 0; index < input.size();
         ++index) {
        seed = seed * 131U + static_cast<std::uint8_t>(input[index]);
    }
    return static_cast<std::size_t>(seed % (input.size() + 1));
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string input(reinterpret_cast<const char*>(data), size);
    std::istringstream stream(input);
    fqc::io::FastqParser parser(stream, kFuzzMaxLineBytes);
    std::vector<fqc::ReadRecord> records;
    std::vector<std::size_t> recordStarts;
    bool sequentialValid = true;
    while (true) {
        const auto before = parser.bytesConsumed();
        auto record = parser.readRecord();
        if (!record.has_value()) {
            sequentialValid = false;
            break;
        }
        if (!record->has_value()) {
            break;
        }
        recordStarts.push_back(skipBlankLines(input, static_cast<std::size_t>(before)));
        fuzzCheck(parser.lastRecordStartBytes() == static_cast<std::uint64_t>(recordStarts.back()));
        records.push_back(std::move(**record));
        std::vector<fqc::ReadRecord> oneRecord;
        oneRecord.push_back(records.back());
        if (!fqc::format::encodeFrame(oneRecord, fqc::format::ArchiveOptions{}).has_value()) {
            // Parser-level success is not enough for a production-valid input:
            // sequence IUPAC and quality byte validation live in encodeFrame.
            sequentialValid = false;
        }
    }

    const auto split = pickSplitOffset(input);
    std::istringstream alignmentStream(input);
    alignmentStream.seekg(static_cast<std::streamoff>(split));
    auto aligned = fqc::pipeline::findFirstRecordStart(alignmentStream, split, kFuzzMaxLineBytes);

    if (sequentialValid) {
        fuzzCheck(aligned.has_value());
        const auto expected = std::lower_bound(recordStarts.begin(), recordStarts.end(), split);
        if (expected == recordStarts.end()) {
            fuzzCheck(!aligned->has_value());
        } else {
            fuzzCheck(aligned->has_value());
            fuzzCheck(**aligned == *expected);
            std::istringstream suffixStream(input);
            suffixStream.seekg(static_cast<std::streamoff>(**aligned));
            // 后缀解析刻意使用 kBuffered，与前面顺序解析的 kUnbuffered 交叉差分，
            // 保证两种缓冲模式在任意有效输入上逐记录完全等价。
            fqc::io::FastqParser suffixParser(
                suffixStream, kFuzzMaxLineBytes, fqc::io::LineBufferMode::kBuffered);
            const auto expectedIndex = static_cast<std::size_t>(expected - recordStarts.begin());
            std::size_t suffixIndex = expectedIndex;
            while (true) {
                auto record = suffixParser.readRecord();
                fuzzCheck(record.has_value());
                if (!record->has_value()) {
                    break;
                }
                fuzzCheck(suffixIndex < records.size());
                fuzzCheck(**record == records[suffixIndex]);
                ++suffixIndex;
            }
            fuzzCheck(suffixIndex == records.size());
        }
    }

    return 0;
}
