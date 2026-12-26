// =============================================================================
// fq-compressor - Concurrent Compression Pipeline
// =============================================================================

#pragma once

#include "fqc/common/error.h"
#include "fqc/common/types.h"
#include "fqc/format/archive.h"
#include "fqc/io/fastq_parser.h"
#include "fqc/pipeline/pipeline_telemetry.h"

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <vector>

namespace fqc::pipeline {

/// Compression result: canonical archive counters, shared telemetry, and the
/// two worker counts specific to this pipeline.
struct PipelineStats : PipelineRunStats {
    std::size_t parserWorkers = 1;
    std::size_t encoderWorkers = 0;
};

/// Concurrent pipeline: a reader thread parses FASTQ and accumulates bounded
/// frames, N encoder workers encode and zstd-compress frames in parallel, and
/// a writer thread emits them in frame-id order (via a reorder buffer). Two
/// bounded MPMC queues decouple the stages. Frame boundaries are naturally
/// independent (see ARCHITECTURE.md), so encoders need no shared mutable
/// state -- each encodes its own frame, tagged with a monotonic id the reorder
/// buffer uses to restore in-order submission to the writer.
class CompressPipeline {
public:
    static constexpr std::size_t kDefaultQueueDepth = 4;
    static constexpr std::size_t kDefaultEncoderParallelism = 4;

    /// Credits held by the two queues plus one frame per encoder worker.
    [[nodiscard]] static constexpr auto inFlightFrameLimit(std::size_t parallelism) noexcept
        -> std::size_t {
        const auto normalized = parallelism == 0 ? std::size_t{1} : parallelism;
        return 2 * (kDefaultQueueDepth - 1) + normalized;
    }

    /// In-flight limiter window plus the reader-local frame awaiting a credit.
    [[nodiscard]] static constexpr auto maxResidentFrames(std::size_t parallelism) noexcept
        -> std::size_t {
        return inFlightFrameLimit(parallelism) + 1;
    }

    explicit CompressPipeline(std::size_t targetFrameBytes,
                              bool paired = false,
                              std::size_t parallelism = kDefaultEncoderParallelism,
                              std::size_t maxLineBytes = io::kDefaultMaxFastqLineBytes);

    /// Run the pipeline. `initialRecords` are emitted first (e.g. a profile
    /// sample already consumed by the caller), then records are streamed from
    /// `primary` (and `mate` when paired). The vector is taken by value so the
    /// caller can move the sample; the reader moves each record into its frame
    /// accumulator and releases the source vector storage after initial playback ends.
    /// On success, `run` finalizes the archive (frame footer + flush) before
    /// returning, so `PipelineStats.archive` is a complete snapshot. On any
    /// stage failure the shared stop_source cancels the others through their stop_token, so
    /// no stage deadlocks waiting on a full push or empty pop.
    [[nodiscard]] auto run(std::istream& primary,
                           std::istream* mate,
                           std::vector<ReadRecord> initialRecords,
                           format::ArchiveWriter& writer) const -> Result<PipelineStats>;

private:
    std::size_t targetFrameBytes_;
    bool paired_;
    std::size_t parallelism_;
    std::size_t maxLineBytes_;
};

}  // namespace fqc::pipeline
