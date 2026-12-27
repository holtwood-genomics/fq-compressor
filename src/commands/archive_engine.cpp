// =============================================================================
// fq-compressor - Archive Engine
// =============================================================================

#include "fqc/commands/archive_engine.h"

#include "fqc/commands/profile.h"
#include "fqc/common/error.h"
#include "fqc/common/types.h"
#include "fqc/io/compressed_stream.h"
#include "fqc/io/fastq_parser.h"
#include "fqc/log.h"
#include "fqc/pipeline/compress_pipeline.h"
#include "fqc/pipeline/decompress_pipeline.h"
#include "fqc/pipeline/parallel_parse_pipeline.h"

#include <algorithm>
#include <array>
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
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "output_support.h"
#include "output_validation.h"

namespace fqc::commands {

namespace {

constexpr std::size_t kMinimumMemoryLimitBytes = std::size_t{64} * 1024 * 1024;

[[nodiscard]] auto validateMemoryLimit(std::size_t memoryLimitBytes) -> VoidResult {
    if (memoryLimitBytes < kMinimumMemoryLimitBytes) {
        return makeVoidError(ErrorCode::kUsageError, "memory limit must be at least 64 MiB");
    }
    return {};
}

constexpr std::size_t kFramePeakToTargetFactor = 4;

/// Split the non-reserved budget across every frame that can hold data at
/// once. `estimateCompressionPeak` / `estimateDecompressionPeak` are
/// frame-local; the 16 MiB codec/runtime reserve is counted once here.
[[nodiscard]] auto maxFrameBytesFor(std::size_t memoryLimitBytes,
                                    std::size_t bufferedFrames,
                                    std::size_t heldBytes) noexcept -> std::size_t {
    return std::min(format::kDefaultMaxFrameBytes,
                    (memoryLimitBytes - format::kCodecMemoryReserveBytes - heldBytes) /
                        bufferedFrames);
}

[[nodiscard]] constexpr auto nsToMs(std::uint64_t ns) -> double {
    constexpr double kNsPerMillisecond = 1e6;
    return static_cast<double>(ns) / kNsPerMillisecond;
}

// 0 保留流水线默认值（4），避免在命令层再复制一份默认并行度常量。
[[nodiscard]] constexpr auto resolveDecoderWorkers(std::size_t requested) noexcept -> std::size_t {
    return requested == 0 ? pipeline::DecompressPipeline::kDefaultDecoderParallelism : requested;
}

/// Build the decode pipeline with the same budget derivation for `decompress`
/// and `verify`: the per-frame limit depends on the decoder count because every
/// in-flight decoder may hold one frame.
[[nodiscard]] auto makeDecompressPipeline(
    std::size_t memoryLimitBytes, std::size_t requestedWorkers) -> pipeline::DecompressPipeline {
    const auto workers = resolveDecoderWorkers(requestedWorkers);
    const auto bufferedFrames = pipeline::DecompressPipeline::maxResidentFrames(workers);
    return {maxFrameBytesFor(memoryLimitBytes, bufferedFrames, 0), memoryLimitBytes, workers};
}

/// Shared telemetry log: one shape for compression and decompression.
void logPipelineTelemetry(const pipeline::PipelineTelemetry& telemetry) {
    const auto& t = telemetry.timings;
    FQC_LOG_INFO(
        "pipeline stages (ms): reader work={:.1f} push={:.1f} | worker pop={:.1f} "
        "work={:.1f} secondary={:.1f} push={:.1f} | writer pop={:.1f} work={:.1f} | wall={:.1f}",
        nsToMs(t.readerWorkNs),
        nsToMs(t.readerPushNs),
        nsToMs(t.workerPopNs),
        nsToMs(t.workerPrimaryNs),
        nsToMs(t.workerSecondaryNs),
        nsToMs(t.workerPushNs),
        nsToMs(t.writerPopNs),
        nsToMs(t.writerWorkNs),
        nsToMs(t.wallNs));
    const auto& inputQueue = telemetry.inputQueueStats;
    const auto& outputQueue = telemetry.outputQueueStats;
    FQC_LOG_INFO(
        "pipeline queues: input pushes={} pops={} pushWaits={} popWaits={} highWater={} | "
        "output pushes={} pops={} pushWaits={} popWaits={} highWater={}",
        inputQueue.pushes,
        inputQueue.pops,
        inputQueue.pushWaits,
        inputQueue.popWaits,
        inputQueue.highWater,
        outputQueue.pushes,
        outputQueue.pops,
        outputQueue.pushWaits,
        outputQueue.popWaits,
        outputQueue.highWater);
    FQC_LOG_INFO("pipeline in-flight credits: highWater={}", telemetry.inFlightHighWater);
}

void logCompressionObservability(const pipeline::PipelineStats& stats) {
    FQC_LOG_INFO(
        "pipeline workers: parser={} encoder={}", stats.parserWorkers, stats.encoderWorkers);
    logPipelineTelemetry(stats.telemetry);
}

void logDecompressionObservability(const pipeline::DecompressStats& stats) {
    FQC_LOG_INFO("pipeline workers: decoder={}", stats.decoderWorkers);
    logPipelineTelemetry(stats.telemetry);
}

/// The encoder's frame-local peak is roughly 4x the retained FASTQ bytes
/// (record strings + raw streams + compressed bound). Keep the accumulation
/// target at a quarter of the peak budget so a closed frame fits before it is
/// handed to the encoder.
[[nodiscard]] auto targetFrameBytesFor(std::size_t requestedTargetFrameBytes,
                                       std::size_t maxFrameBytes) noexcept -> std::size_t {
    return std::min(requestedTargetFrameBytes, maxFrameBytes / kFramePeakToTargetFactor);
}

/// Conservative per-record held memory. The vector's geometric growth can
/// leave up to one extra slot per element, so count two ReadRecord objects;
/// string capacities are what the allocator actually holds.
[[nodiscard]] auto recordHeldBytes(const ReadRecord& record) noexcept -> std::size_t {
    return 2 * sizeof(ReadRecord) + record.id.capacity() + record.comment.capacity() +
        record.sequence.capacity() + record.quality.capacity();
}

/// File size when `path` is a regular uncompressed file (parallel parsing needs
/// random access to uncompressed bytes). Compressed input or a failed stat/probe
/// yields 0, which routes to the sequential reader.
[[nodiscard]] auto uncompressedRegularFileSize(const std::filesystem::path& path) -> std::uint64_t {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error) || error) {
        return 0;
    }
    const auto size = std::filesystem::file_size(path, error);
    if (error) {
        return 0;
    }
    std::ifstream probe(path, std::ios::binary);
    if (!probe) {
        return 0;
    }
    std::array<std::uint8_t, 8> magic{};
    probe.read(reinterpret_cast<char*>(magic.data()), static_cast<std::streamsize>(magic.size()));
    const auto bytesRead = probe.gcount();
    if (io::detectCompressionFormat({magic.data(), static_cast<std::size_t>(bytesRead)}) !=
        io::CompressionFormat::kNone) {
        return 0;
    }
    return size;
}

[[nodiscard]] auto toOperationStats(const format::ArchiveMetadata& metadata,
                                    const format::ArchiveStats& archiveStats,
                                    bool compressing,
                                    std::uint64_t logicalBytes) -> OperationStats {
    return {
        .profile = metadata.profile,
        .paired = metadata.paired,
        .frameCount = archiveStats.frameCount,
        .recordCount = archiveStats.recordCount,
        .totalBases = archiveStats.totalBases,
        .inputBytes = compressing ? logicalBytes : archiveStats.encodedBytes,
        .outputBytes = compressing ? archiveStats.encodedBytes : logicalBytes,
    };
}

/// Held-memory budget for the profile sample (record slots + string
/// capacities), capped at the historical 512 MiB sample cap. Keeping the
/// sample inside this budget leaves the rest for frames and codec scratch.
[[nodiscard]] auto sampleBudgetBytes(std::size_t memoryLimitBytes) noexcept -> std::size_t {
    return std::min(kProfileSampleMaxBytes,
                    (memoryLimitBytes - format::kCodecMemoryReserveBytes) / 8);
}

struct ProfileSample {
    std::vector<ReadRecord> records;
    std::size_t heldBytes = 0;
    std::uint64_t endOffset = 0;
    format::DatasetProfile profile = format::DatasetProfile::kIllumina;
};

[[nodiscard]] auto sampleForAutoProfile(std::istream& primaryStream,
                                        std::istream* mateStream,
                                        std::size_t memoryLimitBytes,
                                        std::size_t maxLineBytes) -> Result<ProfileSample> {
    io::FastqParser primary(primaryStream, maxLineBytes);
    std::optional<io::FastqParser> mate;
    if (mateStream != nullptr) {
        mate.emplace(*mateStream, maxLineBytes);
    }

    ProfileSample result;
    const auto sampleBudget = sampleBudgetBytes(memoryLimitBytes);
    while (result.records.size() < kProfileSampleMaxRecords) {
        FQC_TRY_ASSIGN(pair, io::readRecordPair(primary, mate ? &*mate : nullptr));
        if (!pair.has_value()) {
            break;
        }
        // 采样随后按值移交给流水线并逐条 move 进帧累积器；但它在 drain 前仍可能
        // 与已关闭帧同峰存在，因此按实际持有字节限流并计入预算。必须先加入再
        // 判断是否超预算：readRecordPair 已经消费了输入，消费后丢弃会让
        // 并行路径从采样终点继续时少一对记录。允许最后一对越过预算，随后
        // 的显式检查会保证它没有越过整个可用内存。
        result.heldBytes += recordHeldBytes(pair->first);
        result.records.push_back(std::move(pair->first));
        if (pair->second) {
            result.heldBytes += recordHeldBytes(*pair->second);
            result.records.push_back(std::move(*pair->second));
        }
        if (result.heldBytes >= sampleBudget) {
            break;
        }
    }

    if (result.heldBytes >= memoryLimitBytes - format::kCodecMemoryReserveBytes) {
        return makeError<ProfileSample>(ErrorCode::kUsageError,
                                        "profile sample exceeds the memory budget");
    }

    FQC_TRY_ASSIGN(detected, detectProfile(result.records));
    result.profile = detected;
    result.endOffset = primary.bytesConsumed();
    return result;
}

}  // namespace

auto ArchiveEngine::compress(const CompressionRequest& request) -> Result<OperationStats> {
    FQC_TRY(validateMemoryLimit(request.memoryLimitBytes));
    if (request.targetFrameBytes == 0) {
        return makeError<OperationStats>(ErrorCode::kUsageError,
                                         "target frame size must be positive");
    }
    FQC_TRY(detail::validateOutput(request.inputPath, request.outputPath, request.forceOverwrite));
    if (request.paired() && request.inputPath == "-" && request.matePath == "-") {
        return makeError<OperationStats>(ErrorCode::kUsageError,
                                         "paired inputs cannot both use stdin");
    }
    if (request.paired()) {
        FQC_TRY(detail::validateInputOutputDistinct(request.matePath, request.outputPath));
    }

    // Parallel parsing only engages on uncompressed regular files. Determine
    // the potential reader fan-out before opening the parsers so the per-line
    // cap is shared by sampling and every pipeline worker. Paired mode always
    // runs two active parsers (primary + mate) concurrently in lock-step.
    std::uint64_t inputFileSize = 0;
    if (request.parseWorkers > 0 && !request.paired() && request.inputPath != "-") {
        inputFileSize = uncompressedRegularFileSize(request.inputPath);
    }
    std::size_t potentialReaders = 1;
    if (request.paired()) {
        potentialReaders = 2;
    } else if (inputFileSize > 0) {
        potentialReaders = std::max(std::size_t{1}, request.parseWorkers);
    }
    const auto maxLineBytes = maxFastqLineBytesFor(request.memoryLimitBytes, potentialReaders);

    std::unique_ptr<std::istream> primaryStream;
    std::unique_ptr<std::istream> mateStreamPtr;
    ProfileSample sample;

    if (request.profile.has_value()) {
        // 显式指定 profile 时跳过主线程采样：避免在并行流水线启动前串行读入
        // 最多 5 万条记录 / 512 MiB（长读小文件此前会被采样整份吞掉，并行解析
        // 根本无法触发，且平白增加主线程常驻内存与延迟）。
        sample.profile = *request.profile;
        if (inputFileSize == 0) {
            FQC_TRY_ASSIGN(openedPrimary, io::openInputFile(request.inputPath));
            primaryStream = std::move(openedPrimary);
            if (request.paired()) {
                FQC_TRY_ASSIGN(openedMate, io::openInputFile(request.matePath));
                mateStreamPtr = std::move(openedMate);
            }
        }
    } else {
        FQC_TRY_ASSIGN(openedPrimary, io::openInputFile(request.inputPath));
        primaryStream = std::move(openedPrimary);
        if (request.paired()) {
            FQC_TRY_ASSIGN(openedMate, io::openInputFile(request.matePath));
            mateStreamPtr = std::move(openedMate);
        }
        FQC_TRY_ASSIGN(sampled,
                       sampleForAutoProfile(*primaryStream,
                                            mateStreamPtr ? mateStreamPtr.get() : nullptr,
                                            request.memoryLimitBytes,
                                            maxLineBytes));
        sample = std::move(sampled);
    }

    detail::OutputTransaction outputTransaction(request.outputPath, request.outputPath != "-");
    FQC_TRY_ASSIGN(output, detail::openOutput(outputTransaction.path()));

    // Parallel parsing: uncompressed regular file, workers > 0. gzip is a pure
    // inflate stream, stdin is not seekable, paired lock-step does not
    // parallelize. Parsing resumes at the sample's exact byte offset (0 when
    // profile was given explicitly). Profile sampling may already consume a
    // small file completely; there is no suffix to split in that case, so avoid
    // starting empty parser chunks.
    const bool parallel = inputFileSize > sample.endOffset;
    if (parallel) {
        // 并行 parser 各自打开独立 ifstream，释放采样阶段持有的句柄与缓冲。
        primaryStream.reset();
    }
    const auto encoderWorkers = parallel
        ? std::min(request.parseWorkers,
                   pipeline::ParallelParsePipeline::kDefaultEncoderParallelism)
        : pipeline::CompressPipeline::kDefaultEncoderParallelism;
    // Each pipeline owns its queue/limiter topology; the command layer only
    // asks how many resident frames its budget must cover.
    const auto bufferedFrames = parallel
        ? pipeline::ParallelParsePipeline::maxResidentFrames(request.parseWorkers)
        : pipeline::CompressPipeline::maxResidentFrames(encoderWorkers);
    const auto maxFrameBytes =
        maxFrameBytesFor(request.memoryLimitBytes, bufferedFrames, sample.heldBytes);
    const auto targetFrameBytes = targetFrameBytesFor(request.targetFrameBytes, maxFrameBytes);

    format::ArchiveWriter writer(*output,
                                 {.profile = sample.profile,
                                  .paired = request.paired(),
                                  .maxFrameBytes = maxFrameBytes,
                                  .memoryLimitBytes = request.memoryLimitBytes,
                                  .qualityZstdLevel = request.qualityZstdLevel});

    Result<pipeline::PipelineStats> pipelineResult;
    if (parallel) {
        const pipeline::ParallelParsePipeline parallelEngine(request.inputPath,
                                                             inputFileSize,
                                                             targetFrameBytes,
                                                             sample.endOffset,
                                                             request.parseWorkers,
                                                             maxLineBytes);
        pipelineResult = parallelEngine.run(std::move(sample.records), writer);
    } else {
        const pipeline::CompressPipeline pipelineEngine(
            targetFrameBytes,
            request.paired(),
            pipeline::CompressPipeline::kDefaultEncoderParallelism,
            maxLineBytes);
        std::istream* mateStream = mateStreamPtr ? mateStreamPtr.get() : nullptr;
        pipelineResult =
            pipelineEngine.run(*primaryStream, mateStream, std::move(sample.records), writer);
    }
    FQC_TRY_ASSIGN(pipelineStats, std::move(pipelineResult));
    logCompressionObservability(pipelineStats);
    output.reset();
    FQC_TRY(outputTransaction.commit(request.forceOverwrite));
    return toOperationStats(
        pipelineStats.metadata, pipelineStats.archive, true, pipelineStats.logicalBytes);
}

auto ArchiveEngine::decompress(const DecompressionRequest& request) -> Result<OperationStats> {
    FQC_TRY(validateMemoryLimit(request.memoryLimitBytes));
    FQC_TRY(detail::validateOutput(request.inputPath, request.outputPath, request.forceOverwrite));
    FQC_TRY_ASSIGN(input, io::openInputFile(request.inputPath));
    detail::OutputTransaction outputTransaction(request.outputPath, request.outputPath != "-");
    FQC_TRY_ASSIGN(output, detail::openOutput(outputTransaction.path()));
    const pipeline::DecompressPipeline pipelineEngine =
        makeDecompressPipeline(request.memoryLimitBytes, request.decoderWorkers);
    FQC_TRY_ASSIGN(
        stats,
        pipelineEngine.run(*input, [&](const std::vector<ReadRecord>& records) -> VoidResult {
            for (const auto& record : records) {
                FQC_TRY(detail::writeFastqRecord(*output, record));
            }
            return {};
        }));
    logDecompressionObservability(stats);
    output->flush();
    if (!*output) {
        return makeError<OperationStats>(ErrorCode::kIOError, "failed to flush decompressed FASTQ");
    }
    output.reset();
    FQC_TRY(outputTransaction.commit(request.forceOverwrite));
    return toOperationStats(stats.metadata, stats.archive, false, stats.logicalBytes);
}

auto ArchiveEngine::verify(const std::filesystem::path& inputPath,
                           std::size_t memoryLimitBytes,
                           std::size_t decoderWorkers) -> Result<OperationStats> {
    FQC_TRY(validateMemoryLimit(memoryLimitBytes));
    FQC_TRY_ASSIGN(input, io::openInputFile(inputPath));
    // Same pipeline as decompress with a counting-only sink: full decode and
    // validation, nothing written.
    const pipeline::DecompressPipeline pipelineEngine =
        makeDecompressPipeline(memoryLimitBytes, decoderWorkers);
    FQC_TRY_ASSIGN(stats,
                   pipelineEngine.run(
                       *input, [](const std::vector<ReadRecord>&) -> VoidResult { return {}; }));
    logDecompressionObservability(stats);
    return toOperationStats(stats.metadata, stats.archive, false, stats.logicalBytes);
}

}  // namespace fqc::commands
