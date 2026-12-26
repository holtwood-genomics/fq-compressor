// =============================================================================
// fq-compressor - Archive Engine
// =============================================================================

#pragma once

#include "fqc/common/error.h"
#include "fqc/format/archive.h"
#include "fqc/io/fastq_parser.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>

namespace fqc::commands {

inline constexpr std::size_t kDefaultMemoryLimitBytes = format::kDefaultMemoryLimitBytes;
/// Historical upper bounds for profile sampling. The effective budget is also
/// capped at one eighth of the process memory limit after the codec reserve.
inline constexpr std::size_t kProfileSampleMaxRecords = 50'000;
inline constexpr std::size_t kProfileSampleMaxBytes = 512ULL * 1024ULL * 1024ULL;

/// A single FASTQ record can retain up to four lines, and std::string growth
/// can temporarily double each line's capacity. Dividing the non-reserved
/// budget by 16 per active reader keeps one in-flight record comfortably inside
/// the process budget while leaving room for the profile sample and frame work.
inline constexpr std::size_t kFastqLineMemoryFactor = 16;

/// Per-line byte cap derived from the process memory limit. The 64 MiB default
/// remains an upper bound, so normal high-budget runs keep the historical cap.
[[nodiscard]] constexpr auto maxFastqLineBytesFor(
    std::size_t memoryLimitBytes, std::size_t readerWorkers) noexcept -> std::size_t {
    const auto available = memoryLimitBytes > format::kCodecMemoryReserveBytes
        ? memoryLimitBytes - format::kCodecMemoryReserveBytes
        : std::size_t{0};
    const auto workers = std::max(std::size_t{1}, readerWorkers);
    if (workers > std::numeric_limits<std::size_t>::max() / kFastqLineMemoryFactor) {
        return std::size_t{0};
    }
    return std::min(io::kDefaultMaxFastqLineBytes, available / (kFastqLineMemoryFactor * workers));
}

struct CompressionRequest {
    std::filesystem::path inputPath;
    std::filesystem::path matePath;
    std::filesystem::path outputPath;
    std::optional<format::DatasetProfile> profile;
    /// Whole-process memory budget. Frame and sample limits are derived from it.
    std::size_t memoryLimitBytes = kDefaultMemoryLimitBytes;
    /// Requested retained-byte target for one frame. The engine may lower it
    /// when the budget derived from `memoryLimitBytes` is smaller.
    std::size_t targetFrameBytes = format::kDefaultTargetFrameBytes;
    int qualityZstdLevel = 1;
    /// Parser workers for parallel parsing; 0 forces the sequential reader.
    /// Parallel parsing only engages on uncompressed regular files
    /// (gzip/stdin/paired always use the sequential path regardless).
    std::size_t parseWorkers = 4;
    bool forceOverwrite = false;

    [[nodiscard]] auto paired() const noexcept -> bool {
        return !matePath.empty();
    }
};

struct DecompressionRequest {
    std::filesystem::path inputPath;
    std::filesystem::path outputPath;
    /// Whole-process memory budget; the per-frame decode limit is derived from it.
    std::size_t memoryLimitBytes = kDefaultMemoryLimitBytes;
    /// Decoder workers; 0 keeps the pipeline default (4). Decoding is
    /// CPU-bound, so many-core hosts can raise this independently of I/O.
    std::size_t decoderWorkers = 0;
    bool forceOverwrite = false;
};

struct OperationStats {
    format::DatasetProfile profile = format::DatasetProfile::kIllumina;
    bool paired = false;
    std::uint64_t frameCount = 0;
    std::uint64_t recordCount = 0;
    std::uint64_t totalBases = 0;
    /// Compression reports FASTQ -> archive; decompression and verification
    /// report archive -> logical FASTQ. Verification decodes the full output
    /// but writes no file, so its `outputBytes` is the decoded size.
    std::uint64_t inputBytes = 0;
    std::uint64_t outputBytes = 0;
};

class ArchiveEngine {
public:
    ArchiveEngine() = default;

    [[nodiscard]] static auto compress(const CompressionRequest& request) -> Result<OperationStats>;
    [[nodiscard]] static auto decompress(const DecompressionRequest& request)
        -> Result<OperationStats>;
    /// `memoryLimitBytes` is the whole-process budget; the per-frame decode
    /// limit is derived from it. `decoderWorkers == 0` keeps the pipeline default.
    [[nodiscard]] static auto verify(const std::filesystem::path& inputPath,
                                     std::size_t memoryLimitBytes = kDefaultMemoryLimitBytes,
                                     std::size_t decoderWorkers = 0) -> Result<OperationStats>;
};

}  // namespace fqc::commands
