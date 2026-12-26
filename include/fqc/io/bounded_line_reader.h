// =============================================================================
// fq-compressor - Bounded Line Reader
// =============================================================================

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string>

namespace fqc::io {

/// Strip trailing `\r` left by CRLF inputs after a line reader consumes `\n`.
inline void trimTrailingCr(std::string& str) {
    // 只剥离与换行成对的单个 CRLF 行尾 \r；数据中真实存在的尾随 \r 不是行尾伪影，
    // 必须保留（否则 "SEQ\r\r\n" 会丢两个字节，破坏逐字节无损）。
    // 边界说明：LF-only 文件里字段内容恰以单个 \r 结尾时，该 \r 与 CRLF 行尾在
    // 字节流上不可区分，会被一并规范化——字节级无损契约仅对 LF-only 规范 FASTQ 成立。
    if (!str.empty() && str.back() == '\r') {
        str.pop_back();
    }
}

/// Fixed scratch size used for chunked line reads. It is large enough to keep
/// ordinary FASTQ lines in one chunk while bounding the scratch memory owned by
/// each reader.
inline constexpr std::size_t kBoundedLineChunkBytes = std::size_t{64} * 1024;

enum class BoundedLineStatus : std::uint8_t { kLine, kEndOfFile, kTooLong, kStreamError };

struct BoundedLineResult {
    BoundedLineStatus status = BoundedLineStatus::kEndOfFile;
    /// Raw bytes consumed by this call, including the line delimiter. For a
    /// too-long line it also includes the drained remainder of that line.
    std::uint64_t rawBytes = 0;
};

/// Chunked single-line reader shared by the FASTQ parser and parallel boundary
/// alignment. Unlike `std::getline(std::string&)`, it never allocates the whole
/// physical line before enforcing the caller-provided byte cap.
///
/// The reader does not buffer beyond the underlying stream's current position;
/// callers that seek the stream remain responsible for the stream position.
class BoundedLineReader {
public:
    explicit BoundedLineReader(std::istream& stream, std::size_t maxLineBytes)
        : stream_(stream), maxLineBytes_(maxLineBytes) {}

    /// Read one physical line. A successful line has one trailing `\r` removed
    /// (CRLF normalization), matching the FASTQ parser's canonical line model.
    /// `kTooLong` drains the rest of the physical line so the stream position
    /// stays deterministic; `line` then contains only the accepted prefix.
    [[nodiscard]] auto readLine(std::string& line) -> BoundedLineResult;

private:
    std::istream& stream_;
    std::size_t maxLineBytes_;
    std::array<char, kBoundedLineChunkBytes> chunk_{};
};

}  // namespace fqc::io
