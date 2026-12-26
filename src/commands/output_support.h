// =============================================================================
// fq-compressor - Shared Command Output Support
// =============================================================================

#pragma once

#include "fqc/common/error.h"
#include "fqc/common/types.h"

#include <filesystem>
#include <iosfwd>
#include <memory>

namespace fqc::commands::detail {

/// Staged output file that publishes atomically on commit and removes the
/// staging file on destruction when not committed. "-" denotes stdout and is
/// never staged or removed.
class OutputTransaction {
public:
    OutputTransaction(std::filesystem::path finalPath, bool useStaging);
    ~OutputTransaction();

    OutputTransaction(const OutputTransaction&) = delete;
    auto operator=(const OutputTransaction&) -> OutputTransaction& = delete;
    OutputTransaction(OutputTransaction&&) = delete;
    auto operator=(OutputTransaction&&) -> OutputTransaction& = delete;

    [[nodiscard]] auto path() const noexcept -> const std::filesystem::path&;
    [[nodiscard]] auto commit(bool forceOverwrite) -> VoidResult;

private:
    std::filesystem::path finalPath_;
    std::filesystem::path stagingPath_;
    bool committed_ = false;
};

/// Open `path` for binary output, with "-" mapped to stdout.
[[nodiscard]] auto openOutput(const std::filesystem::path& path)
    -> Result<std::unique_ptr<std::ostream>>;

/// Write one canonical LF FASTQ record and fail closed on stream errors.
[[nodiscard]] auto writeFastqRecord(std::ostream& output, const ReadRecord& record) -> VoidResult;

}  // namespace fqc::commands::detail
