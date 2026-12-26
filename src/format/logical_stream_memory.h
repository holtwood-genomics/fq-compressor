// =============================================================================
// fq-compressor - Logical Stream Decoding Memory Estimate
// =============================================================================

#pragma once

#include "fqc/common/types.h"

#include <cstddef>
#include <limits>
#include <optional>

namespace fqc::format::detail {

[[nodiscard]] inline auto checkedAddSize(std::size_t& destination,
                                         std::size_t value) noexcept -> bool {
    if (value > std::numeric_limits<std::size_t>::max() - destination) {
        return false;
    }
    destination += value;
    return true;
}

/// Estimate the frame/block-local resident bytes needed while compressed
/// payloads, decompressed logical streams and decoded records coexist. The
/// optional is empty only on size_t overflow; callers attach their own format-
/// specific error message.
[[nodiscard]] inline auto logicalStreamDecodingPeak(std::size_t rawIds,
                                                    std::size_t ids,
                                                    std::size_t rawSequences,
                                                    std::size_t sequences,
                                                    std::size_t rawQualities,
                                                    std::size_t qualities,
                                                    std::size_t recordCount) noexcept
    -> std::optional<std::size_t> {
    std::size_t peak = 0;
    if (recordCount > std::numeric_limits<std::size_t>::max() / (sizeof(ReadRecord) * 2) ||
        !checkedAddSize(peak, recordCount * sizeof(ReadRecord) * 2)) {
        return std::nullopt;
    }
    // 每路解压后的逻辑流在解码期间持有一份。
    for (const auto rawSize : {rawIds, rawSequences, rawQualities}) {
        if (!checkedAddSize(peak, rawSize)) {
            return std::nullopt;
        }
    }
    // decodeLogicalStreams 会把逻辑流复制进 ReadRecord 的字符串：id/comment
    // 与 quality 各约一倍 raw 大小，序列是 2-bit 打包，解码后约 4 倍。
    constexpr std::size_t kPackedSequenceExpansion = 4;
    if (rawSequences > std::numeric_limits<std::size_t>::max() / kPackedSequenceExpansion) {
        return std::nullopt;
    }
    const std::size_t expandedSequences = rawSequences * kPackedSequenceExpansion;
    if (!checkedAddSize(peak, rawIds) || !checkedAddSize(peak, expandedSequences) ||
        !checkedAddSize(peak, rawQualities)) {
        return std::nullopt;
    }
    // 压缩输入块在解码记录前一直存活，也必须计入同一峰值。
    for (const auto encodedSize : {ids, sequences, qualities}) {
        if (!checkedAddSize(peak, encodedSize)) {
            return std::nullopt;
        }
    }
    return peak;
}

}  // namespace fqc::format::detail
