// =============================================================================
// fq-compressor - Bounded Line Reader Implementation
// =============================================================================

#include "fqc/io/bounded_line_reader.h"

#include <istream>
#include <limits>

namespace fqc::io {

auto BoundedLineReader::readLine(std::string& line) -> BoundedLineResult {
    line.clear();
    std::uint64_t rawBytes = 0;
    bool readAny = false;

    while (true) {
        stream_.getline(chunk_.data(), static_cast<std::streamsize>(chunk_.size()));
        const auto extracted = static_cast<std::size_t>(stream_.gcount());
        rawBytes += static_cast<std::uint64_t>(extracted);
        // getline 在「读到 EOF 但已取到字符」时只置 eofbit、不置 failbit；
        // 只有真正遇到 '\n' 才是分隔符。把 eof 当成分隔符会吃掉最后一行的
        // 末字符（无尾随换行的合法记录会被截断）。
        const bool hasDelimiter = !stream_.fail() && !stream_.eof();
        const std::size_t contentBytes = extracted - (hasDelimiter && extracted > 0 ? 1U : 0U);

        if (contentBytes > 0) {
            if (line.size() + contentBytes > maxLineBytes_) {
                // 只有当前物理行尚未读完时才需要排空；若分隔符已在本 chunk 中
                // 消费，无条件 ignore 会吃掉下一行。gcount 由 ignore 更新，补齐
                // 错误行被排空部分的字节记账。
                if (!hasDelimiter && !stream_.eof()) {
                    stream_.clear();
                    stream_.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
                    rawBytes += static_cast<std::uint64_t>(stream_.gcount());
                }
                return {.status = BoundedLineStatus::kTooLong, .rawBytes = rawBytes};
            }
            line.append(chunk_.data(), contentBytes);
            readAny = true;
        }

        if (hasDelimiter) {
            break;
        }
        if (stream_.eof()) {
            break;
        }
        if (stream_.bad()) {
            return {.status = BoundedLineStatus::kStreamError, .rawBytes = rawBytes};
        }
        // 未遇到分隔符且未到 EOF：缓冲区满，清除 failbit 后继续下一块。
        stream_.clear();
    }

    if (!readAny && rawBytes == 0) {
        return {.status = BoundedLineStatus::kEndOfFile, .rawBytes = rawBytes};
    }

    trimTrailingCr(line);
    return {.status = BoundedLineStatus::kLine, .rawBytes = rawBytes};
}

}  // namespace fqc::io
