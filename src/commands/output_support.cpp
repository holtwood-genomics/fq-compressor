// =============================================================================
// fq-compressor - Shared Command Output Support Implementation
// =============================================================================

#include "output_support.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <ostream>
#include <string>
#include <system_error>
#include <utility>

namespace fqc::commands::detail {

OutputTransaction::OutputTransaction(std::filesystem::path finalPath, bool useStaging)
    : finalPath_(std::move(finalPath)), stagingPath_(finalPath_) {
    if (useStaging && finalPath_ != "-") {
        static std::atomic<std::uint64_t> sequence = 0;
        const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
        stagingPath_ += ".tmp." + std::to_string(timestamp) + "." +
            std::to_string(sequence.fetch_add(1, std::memory_order_relaxed));
    }
}

OutputTransaction::~OutputTransaction() {
    if (!committed_ && stagingPath_ != finalPath_) {
        std::error_code ignored;
        std::filesystem::remove(stagingPath_, ignored);
    }
}

auto OutputTransaction::path() const noexcept -> const std::filesystem::path& {
    return stagingPath_;
}

auto OutputTransaction::commit(bool forceOverwrite) -> VoidResult {
    if (stagingPath_ == finalPath_) {
        committed_ = true;
        return {};
    }

    std::error_code error;
    const auto outputExists = std::filesystem::exists(finalPath_, error);
    if (error) {
        return makeVoidError(ErrorCode::kIOError,
                             "failed to inspect output path: " + error.message());
    }
    if (outputExists && !forceOverwrite) {
        return makeVoidError(ErrorCode::kIOError, "output already exists: " + finalPath_.string());
    }
    std::filesystem::rename(stagingPath_, finalPath_, error);
    if (error && forceOverwrite && outputExists) {
        error.clear();
        std::filesystem::remove(finalPath_, error);
        if (!error) {
            std::filesystem::rename(stagingPath_, finalPath_, error);
        }
    }
    if (error) {
        return makeVoidError(ErrorCode::kIOError, "failed to publish output: " + error.message());
    }
    committed_ = true;
    return {};
}

auto openOutput(const std::filesystem::path& path) -> Result<std::unique_ptr<std::ostream>> {
    if (path == "-") {
        return std::unique_ptr<std::ostream>(std::make_unique<std::ostream>(std::cout.rdbuf()));
    }
    auto stream = std::make_unique<std::ofstream>(path, std::ios::binary);
    if (!stream->is_open()) {
        return makeError<std::unique_ptr<std::ostream>>(
            ErrorCode::kIOError, "cannot create output file: " + path.string());
    }
    return std::unique_ptr<std::ostream>(std::move(stream));
}

auto writeFastqRecord(std::ostream& output, const ReadRecord& record) -> VoidResult {
    output << '@' << record.id;
    if (!record.comment.empty()) {
        // comment 已含前导分隔空格（见 FastqParser），原样拼接即可，勿再补空格。
        output << record.comment;
    }
    output << '\n' << record.sequence << "\n+\n" << record.quality << '\n';
    if (!output) {
        return makeVoidError(ErrorCode::kIOError, "failed to write decompressed FASTQ");
    }
    return {};
}

}  // namespace fqc::commands::detail
