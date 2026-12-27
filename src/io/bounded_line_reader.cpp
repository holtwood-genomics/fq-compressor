// =============================================================================
// fq-compressor - Bounded Line Reader Implementation
// =============================================================================

#include "fqc/io/bounded_line_reader.h"

#include <cstring>
#include <istream>
#include <limits>

namespace fqc::io {

auto BoundedLineReader::readLine(std::string& line) -> BoundedLineResult {
    if (mode_ == LineBufferMode::kBuffered) {
        return readLineBuffered(line);
    }
    return readLineUnbuffered(line);
}

auto BoundedLineReader::readLineUnbuffered(std::string& line) -> BoundedLineResult {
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

auto BoundedLineReader::refillBuffered() -> RefillStatus {
    // badbit 必须优先于 eofbit 检查：上一批部分读可能既产出有效前缀又置 badbit，
    // 前缀消费完后下一次 refill 必须显式报 kError，不能把硬错误折叠成 EOF。
    if (stream_.bad()) {
        return RefillStatus::kError;
    }
    if (stream_.eof()) {
        return RefillStatus::kEof;
    }
    stream_.read(chunk_.data(), static_cast<std::streamsize>(chunk_.size()));
    bufEnd_ = static_cast<std::size_t>(stream_.gcount());
    bufPos_ = 0;
    if (bufEnd_ > 0) {
        return RefillStatus::kData;
    }
    return stream_.bad() ? RefillStatus::kError : RefillStatus::kEof;
}

void BoundedLineReader::drainBufferedLine(std::uint64_t& rawBytes) {
    while (true) {
        if (bufPos_ == bufEnd_ && refillBuffered() != RefillStatus::kData) {
            return;
        }
        const auto* start = chunk_.data() + bufPos_;
        const auto avail = bufEnd_ - bufPos_;
        const auto* newline = static_cast<const char*>(std::memchr(start, '\n', avail));
        if (newline != nullptr) {
            const auto consumed = static_cast<std::size_t>(newline - start) + 1U;
            bufPos_ += consumed;
            rawBytes += static_cast<std::uint64_t>(consumed);
            return;
        }
        bufPos_ = bufEnd_;
        rawBytes += static_cast<std::uint64_t>(avail);
    }
}

auto BoundedLineReader::readLineBuffered(std::string& line) -> BoundedLineResult {
    line.clear();
    std::uint64_t rawBytes = 0;
    bool readAny = false;

    while (true) {
        if (bufPos_ == bufEnd_) {
            const auto refilled = refillBuffered();
            if (refilled == RefillStatus::kError) {
                return {.status = BoundedLineStatus::kStreamError, .rawBytes = rawBytes};
            }
            if (refilled == RefillStatus::kEof) {
                break;
            }
        }

        const auto* start = chunk_.data() + bufPos_;
        const auto avail = bufEnd_ - bufPos_;
        const auto* newline = static_cast<const char*>(std::memchr(start, '\n', avail));
        if (newline != nullptr) {
            const auto contentBytes = static_cast<std::size_t>(newline - start);
            const auto consumed = contentBytes + 1U;
            bufPos_ += consumed;
            rawBytes += static_cast<std::uint64_t>(consumed);
            if (line.size() + contentBytes > maxLineBytes_) {
                return {.status = BoundedLineStatus::kTooLong, .rawBytes = rawBytes};
            }
            if (contentBytes > 0) {
                line.append(start, contentBytes);
            }
            trimTrailingCr(line);
            return {.status = BoundedLineStatus::kLine, .rawBytes = rawBytes};
        }

        bufPos_ = bufEnd_;
        rawBytes += static_cast<std::uint64_t>(avail);
        if (line.size() + avail > maxLineBytes_) {
            drainBufferedLine(rawBytes);
            return {.status = BoundedLineStatus::kTooLong, .rawBytes = rawBytes};
        }
        line.append(start, avail);
        readAny = true;
    }

    if (!readAny && rawBytes == 0) {
        return {.status = BoundedLineStatus::kEndOfFile, .rawBytes = rawBytes};
    }

    trimTrailingCr(line);
    return {.status = BoundedLineStatus::kLine, .rawBytes = rawBytes};
}

}  // namespace fqc::io
