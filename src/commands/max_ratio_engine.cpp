// =============================================================================
// fq-compressor - Experimental Max-Ratio Engine
// =============================================================================

#include "fqc/commands/max_ratio_engine.h"

#include "fqc/commands/profile.h"
#include "fqc/common/error.h"
#include "fqc/common/types.h"
#include "fqc/io/compressed_stream.h"
#include "fqc/io/fastq_parser.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "output_support.h"
#include "output_validation.h"

namespace fqc::commands {

namespace {

constexpr std::size_t kMaxEngineReserveBytes = std::size_t{16} * 1024 * 1024;
constexpr std::size_t kMaxMinimumMemoryBytes = std::size_t{64} * 1024 * 1024;

[[nodiscard]] auto validateMemoryLimit(std::size_t memoryLimitBytes) -> VoidResult {
    if (memoryLimitBytes < kMaxMinimumMemoryBytes) {
        return makeVoidError(ErrorCode::kUsageError, "memory limit must be at least 64 MiB");
    }
    return {};
}

[[nodiscard]] auto maxBlockBytesFor(std::size_t memoryLimitBytes) noexcept -> std::size_t {
    return std::min(format::kMaxDefaultBlockBytes, (memoryLimitBytes - kMaxEngineReserveBytes) / 8);
}

[[nodiscard]] auto toOperationStats(const format::MaxArchiveMetadata& metadata,
                                    const format::MaxArchiveStats& archiveStats,
                                    bool compressing,
                                    std::uint64_t logicalBytes) -> OperationStats {
    return {
        .profile = metadata.profile,
        .paired = false,
        .frameCount = archiveStats.blockCount,
        .recordCount = archiveStats.recordCount,
        .totalBases = archiveStats.totalBases,
        .inputBytes = compressing ? logicalBytes : archiveStats.encodedBytes,
        .outputBytes = compressing ? archiveStats.encodedBytes : logicalBytes,
    };
}

[[nodiscard]] auto readNextBlock(io::FastqParser& parser,
                                 std::uint64_t targetBlockBases,
                                 std::uint64_t& logicalBytes) -> Result<std::vector<ReadRecord>> {
    std::vector<ReadRecord> block;
    std::uint64_t bases = 0;
    while (bases < targetBlockBases) {
        auto record = parser.readRecord();
        if (!record) {
            return makeError<std::vector<ReadRecord>>(record.error());
        }
        if (!record->has_value()) {
            break;
        }
        // record 已由 has_value() 保证 engaged；检查器无法跨 Result<optional> 推导。
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        auto& value = **record;
        bases += value.sequence.size();
        logicalBytes += canonicalFastqBytes(value);
        block.push_back(std::move(value));
    }
    return block;
}

}  // namespace

auto MaxRatioEngine::compress(const MaxCompressionRequest& request) -> Result<OperationStats> {
    FQC_TRY(validateMemoryLimit(request.memoryLimitBytes));
    if (request.targetBlockBases == 0 || request.maxBlockBytes == 0) {
        return makeError<OperationStats>(ErrorCode::kUsageError, "block size must be positive");
    }
    FQC_TRY(detail::validateOutput(request.inputPath, request.outputPath, request.forceOverwrite));
    FQC_TRY_ASSIGN(input, io::openInputFile(request.inputPath));
    io::FastqParser parser(
        *input, maxFastqLineBytesFor(request.memoryLimitBytes, 1), io::LineBufferMode::kBuffered);

    std::uint64_t logicalBytes = 0;
    auto firstBlock = readNextBlock(parser, request.targetBlockBases, logicalBytes);
    if (!firstBlock) {
        return makeError<OperationStats>(firstBlock.error());
    }

    format::DatasetProfile profile = format::DatasetProfile::kIllumina;
    if (!firstBlock->empty()) {
        if (request.profile.has_value()) {
            profile = *request.profile;
        } else {
            auto detected = detectProfile(*firstBlock);
            if (!detected) {
                return makeError<OperationStats>(detected.error());
            }
            profile = *detected;
        }
    }

    detail::OutputTransaction outputTransaction(request.outputPath, request.outputPath != "-");
    FQC_TRY_ASSIGN(output, detail::openOutput(outputTransaction.path()));
    format::MaxArchiveWriter writer(
        *output,
        {.profile = profile,
         .maxBlockBytes =
             std::min(request.maxBlockBytes, maxBlockBytesFor(request.memoryLimitBytes)),
         .memoryLimitBytes = request.memoryLimitBytes,
         .zstdLevel = request.zstdLevel});

    if (!firstBlock->empty()) {
        FQC_TRY(writer.writeBlock(*firstBlock));
    }
    for (;;) {
        auto block = readNextBlock(parser, request.targetBlockBases, logicalBytes);
        if (!block) {
            return makeError<OperationStats>(block.error());
        }
        if (block->empty()) {
            break;
        }
        FQC_TRY(writer.writeBlock(*block));
    }
    FQC_TRY(writer.finish());
    output.reset();
    FQC_TRY(outputTransaction.commit(request.forceOverwrite));
    return toOperationStats(writer.metadata(), writer.stats(), true, logicalBytes);
}

auto MaxRatioEngine::decompress(const MaxDecompressionRequest& request) -> Result<OperationStats> {
    FQC_TRY(validateMemoryLimit(request.memoryLimitBytes));
    FQC_TRY(detail::validateOutput(request.inputPath, request.outputPath, request.forceOverwrite));
    FQC_TRY_ASSIGN(input, io::openInputFile(request.inputPath));
    detail::OutputTransaction outputTransaction(request.outputPath, request.outputPath != "-");
    FQC_TRY_ASSIGN(output, detail::openOutput(outputTransaction.path()));

    format::MaxArchiveReader reader(
        *input, maxBlockBytesFor(request.memoryLimitBytes), request.memoryLimitBytes);
    FQC_TRY(reader.open());
    std::uint64_t logicalBytes = 0;
    for (;;) {
        auto block = reader.readBlock();
        if (!block) {
            return makeError<OperationStats>(block.error());
        }
        if (!block->has_value()) {
            break;
        }
        // block 已由 has_value() 保证 engaged；检查器无法跨 Result<optional> 推导。
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        for (const auto& record : **block) {
            logicalBytes += canonicalFastqBytes(record);
            FQC_TRY(detail::writeFastqRecord(*output, record));
        }
    }
    output->flush();
    if (!*output) {
        return makeError<OperationStats>(ErrorCode::kIOError, "failed to flush decompressed FASTQ");
    }
    output.reset();
    FQC_TRY(outputTransaction.commit(request.forceOverwrite));
    return toOperationStats(reader.metadata(), reader.stats(), false, logicalBytes);
}

auto MaxRatioEngine::verify(const std::filesystem::path& inputPath,
                            std::size_t memoryLimitBytes) -> Result<OperationStats> {
    FQC_TRY(validateMemoryLimit(memoryLimitBytes));
    FQC_TRY_ASSIGN(input, io::openInputFile(inputPath));
    format::MaxArchiveReader reader(*input, maxBlockBytesFor(memoryLimitBytes), memoryLimitBytes);
    FQC_TRY(reader.open());
    std::uint64_t logicalBytes = 0;
    for (;;) {
        auto block = reader.readBlock();
        if (!block) {
            return makeError<OperationStats>(block.error());
        }
        if (!block->has_value()) {
            break;
        }
        // block 已由 has_value() 保证 engaged；检查器无法跨 Result<optional> 推导。
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        for (const auto& record : **block) {
            logicalBytes += canonicalFastqBytes(record);
        }
    }
    return toOperationStats(reader.metadata(), reader.stats(), false, logicalBytes);
}

}  // namespace fqc::commands
