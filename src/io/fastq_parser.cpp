// =============================================================================
// fq-compressor - FASTQ Parser Implementation
// =============================================================================

#include "fqc/io/fastq_parser.h"

#include <istream>
#include <string>

namespace fqc::io {

FastqParser::FastqParser(std::istream& stream, std::size_t maxLineBytes, LineBufferMode bufferMode)
    : maxLineBytes_(maxLineBytes), lineReader_(stream, maxLineBytes, bufferMode) {}

auto FastqParser::readRecord() -> Result<std::optional<ReadRecord>> {
    if (eof_) {
        return std::optional<ReadRecord>{};
    }

    auto& idLine = idLine_;
    std::uint64_t headerStart = bytesConsumed_;
    FQC_TRY_ASSIGN(hasHeader, readLineChecked(idLine));
    if (!hasHeader) {
        return std::optional<ReadRecord>{};
    }

    while (idLine.empty()) {
        headerStart = bytesConsumed_;
        FQC_TRY_ASSIGN(hasNextHeader, readLineChecked(idLine));
        if (!hasNextHeader) {
            return std::optional<ReadRecord>{};
        }
    }

    if (idLine[0] != '@') {
        return std::unexpected(formatError("expected '@'"));
    }

    ReadRecord record;
    std::string_view idView(idLine);
    idView.remove_prefix(1);

    auto spacePos = idView.find(' ');
    if (spacePos != std::string_view::npos) {
        record.id = std::string(idView.substr(0, spacePos));
        // comment 保留首个分隔空格起（含该空格）的整段文本：重建时 id+comment 原样拼接，
        // 使 "@id "（仅一个尾随空格）这样的头部也能逐字节往返（无损硬约束）。仅存 comment
        // 文本、重建时补空格的旧口径会在 comment 为空时丢失该空格。
        record.comment = std::string(idView.substr(spacePos));
    } else {
        record.id = std::string(idView);
    }

    if (record.id.empty()) {
        return std::unexpected(formatError("empty read ID"));
    }

    FQC_TRY(readRequiredLine(record.sequence));
    if (record.sequence.empty()) {
        return std::unexpected(formatError("empty sequence"));
    }

    auto& plusLine = plusLine_;
    FQC_TRY(readRequiredLine(plusLine));
    if (plusLine.empty() || plusLine[0] != '+') {
        return std::unexpected(formatError("expected '+'"));
    }
    // 归档只重建裸 '+'；接受 "+id"/"+desc" 会让解压输出静默改写该行，
    // 违反字节级无损承诺。显式拒绝，而不是悄悄丢弃这段文本。
    if (plusLine.size() != 1) {
        return std::unexpected(formatError(
            "'+' line must be bare; per-read '+' content is not stored by the archive format"));
    }

    FQC_TRY(readRequiredLine(record.quality));
    if (record.quality.size() != record.sequence.size()) {
        return std::unexpected(formatError("quality length does not match sequence length"));
    }

    lastRecordStartBytes_ = headerStart;
    return std::optional<ReadRecord>(std::move(record));
}

auto FastqParser::readLine(std::string& line) -> bool {
    if (eof_) {
        return false;
    }

    const auto read = lineReader_.readLine(line);
    bytesConsumed_ += read.rawBytes;
    switch (read.status) {
        case BoundedLineStatus::kLine:
            ++lineNumber_;
            return true;
        case BoundedLineStatus::kEndOfFile:
            eof_ = true;
            return false;
        case BoundedLineStatus::kTooLong:
            lineTooLong_ = true;
            return false;
        case BoundedLineStatus::kStreamError:
            streamError_ = true;
            eof_ = true;
            return false;
    }
    return false;
}

auto FastqParser::readLineChecked(std::string& line) -> Result<bool> {
    if (readLine(line)) {
        return true;
    }
    if (lineTooLong_) {
        return makeError<bool>(formatError("FASTQ line exceeds maximum length of " +
                                           std::to_string(maxLineBytes_) + " bytes"));
    }
    if (streamError_) {
        return makeError<bool>(streamReadError());
    }
    return false;
}

auto FastqParser::readRequiredLine(std::string& line) -> VoidResult {
    FQC_TRY_ASSIGN(hasLine, readLineChecked(line));
    if (!hasLine) {
        return makeVoidError(ErrorCode::kFormatError,
                             "invalid FASTQ: unexpected EOF at line " +
                                 std::to_string(lineNumber_));
    }
    return {};
}

auto FastqParser::formatError(std::string_view detail) const -> Error {
    return Error{ErrorCode::kFormatError,
                 "invalid FASTQ at line " + std::to_string(lineNumber_) + ": " +
                     std::string(detail)};
}

auto FastqParser::streamReadError() -> Error {
    return Error{ErrorCode::kIOError, "input stream read error while parsing FASTQ"};
}

auto readRecordPair(FastqParser& primary, FastqParser* mate) -> Result<std::optional<ReadPair>> {
    FQC_TRY_ASSIGN(first, primary.readRecord());
    if (!first.has_value()) {
        if (mate != nullptr) {
            FQC_TRY_ASSIGN(second, mate->readRecord());
            if (second.has_value()) {
                return makeError<std::optional<ReadPair>>(
                    ErrorCode::kFormatError, "paired inputs have different record counts");
            }
        }
        return std::optional<ReadPair>{};
    }
    ReadPair pair;
    pair.first = std::move(*first);
    if (mate != nullptr) {
        FQC_TRY_ASSIGN(second, mate->readRecord());
        if (!second.has_value()) {
            return makeError<std::optional<ReadPair>>(ErrorCode::kFormatError,
                                                      "paired inputs have different record counts");
        }
        pair.second = std::move(*second);
    }
    return std::optional<ReadPair>{std::move(pair)};
}

}  // namespace fqc::io
