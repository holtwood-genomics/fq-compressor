// =============================================================================
// fq-compressor - Shared Command Output Validation
// =============================================================================

#pragma once

#include "fqc/common/error.h"

#include <filesystem>

namespace fqc::commands::detail {

/// Validate one command output target against overwrite rules and its primary
/// input. `-` denotes stdin/stdout and is exempt from filesystem identity
/// checks.
[[nodiscard]] auto validateOutput(const std::filesystem::path& inputPath,
                                  const std::filesystem::path& outputPath,
                                  bool forceOverwrite) -> VoidResult;

/// Validate an additional input (for example a paired-end mate) against the
/// same output target. Lexical equality, symlinks and hard links are rejected
/// when both paths exist; this remains a best-effort preflight check rather
/// than a filesystem raceproofing mechanism.
[[nodiscard]] auto validateInputOutputDistinct(
    const std::filesystem::path& inputPath, const std::filesystem::path& outputPath) -> VoidResult;

}  // namespace fqc::commands::detail
