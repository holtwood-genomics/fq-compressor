// =============================================================================
// fq-compressor - FASTQ Parser
// =============================================================================

#pragma once

#include "fqc/common/error.h"
#include "fqc/common/types.h"
#include "fqc/io/bounded_line_reader.h"

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

namespace fqc::io {

/// Upper bound for a single FASTQ line. Real reads top out at a few megabases,
/// so the cap turns a malformed or hostile multi-gigabyte line into a clean
/// format error instead of an unbounded allocation. A line beyond the cap
/// still aborts the parse; in pipeline workers the abort surfaces through the
/// exception barrier as an internal error rather than std::terminate.
inline constexpr std::size_t kDefaultMaxFastqLineBytes = std::size_t{64} * 1024 * 1024;

class FastqParser {
public:
    /// `maxLineBytes` bounds a single line before it is handed to validation;
    /// defaults to `kDefaultMaxFastqLineBytes`. `bufferMode` defaults to
    /// `kUnbuffered` so callers that hand the stream to another reader keep
    /// exact stream positioning; forward-only pipeline parsers pass `kBuffered`.
    explicit FastqParser(std::istream& stream,
                         std::size_t maxLineBytes = kDefaultMaxFastqLineBytes,
                         LineBufferMode bufferMode = LineBufferMode::kUnbuffered);

    [[nodiscard]] auto readRecord() -> Result<std::optional<ReadRecord>>;

    /// Raw bytes consumed so far, including line delimiters (and any `\r`
    /// later trimmed). Exact for plain uncompressed streams -- use it to
    /// resume parsing from the same byte offset. For gzip streams it counts
    /// *decompressed* bytes, which do not map to file offsets.
    [[nodiscard]] auto bytesConsumed() const noexcept -> std::uint64_t {
        return bytesConsumed_;
    }

    /// Logical byte offset of the most recently returned record's header line,
    /// relative to this parser's first byte and measured in the same units as
    /// `bytesConsumed()`. Blank physical lines skipped before that header are
    /// not included. The value is meaningful only after `readRecord()` returns
    /// a record.
    [[nodiscard]] auto lastRecordStartBytes() const noexcept -> std::uint64_t {
        return lastRecordStartBytes_;
    }

private:
    [[nodiscard]] auto readLine(std::string& line) -> bool;
    /// Read one physical line, distinguishing clean EOF (`false`) from a
    /// malformed line or an underlying stream failure (an error).
    [[nodiscard]] auto readLineChecked(std::string& line) -> Result<bool>;
    /// Fail with `kIOError` on stream failure, `kFormatError` on unexpected EOF
    /// or on a line exceeding `maxLineBytes_`.
    [[nodiscard]] auto readRequiredLine(std::string& line) -> VoidResult;
    [[nodiscard]] auto formatError(std::string_view detail) const -> Error;
    /// Error when the underlying stream fails (e.g. corrupt gzip), as opposed
    /// to a clean EOF. The streambuf signals this via badbit.
    [[nodiscard]] static auto streamReadError() -> Error;

    std::size_t maxLineBytes_;
    BoundedLineReader lineReader_;
    std::uint64_t lineNumber_ = 0;
    std::uint64_t bytesConsumed_ = 0;
    std::uint64_t lastRecordStartBytes_ = 0;
    bool eof_ = false;
    bool streamError_ = false;
    /// Set when a read line exceeded `maxLineBytes_`; the next readRecord
    /// surfaces it as `kFormatError` instead of treating the line as EOF.
    bool lineTooLong_ = false;
    /// Per-parser scratch buffers. Reusing them keeps the header and '+' line
    /// capacity across records instead of allocating two fresh strings per
    /// record; a parser is owned by one reader/worker thread, so this is safe.
    std::string idLine_;
    std::string plusLine_;
};

/// One pair of reads; `second` is empty in single-end mode.
struct ReadPair {
    ReadRecord first;
    std::optional<ReadRecord> second;
};

/// Read the next record (or pair, when `mate` is non-null).
/// - success + value: a record; `second` is set in paired mode
/// - success + empty: clean EOF; both ends EOF in paired mode
/// - error: parse failure, or paired record counts disagree (`kFormatError`)
[[nodiscard]] auto readRecordPair(FastqParser& primary,
                                  FastqParser* mate) -> Result<std::optional<ReadPair>>;

}  // namespace fqc::io
