// =============================================================================
// fq-compressor - Shared Command Output Validation Implementation
// =============================================================================

#include "output_validation.h"

#include <system_error>

namespace fqc::commands::detail {

auto validateInputOutputDistinct(const std::filesystem::path& inputPath,
                                 const std::filesystem::path& outputPath) -> VoidResult {
    if (inputPath.empty() || outputPath.empty() || inputPath == "-" || outputPath == "-") {
        return {};
    }
    if (inputPath == outputPath) {
        return makeVoidError(ErrorCode::kUsageError, "input and output paths must differ");
    }

    std::error_code error;
    const bool outputExists = std::filesystem::exists(outputPath, error);
    if (error) {
        return makeVoidError(ErrorCode::kIOError, "cannot inspect output path: " + error.message());
    }
    if (!outputExists) {
        return {};
    }

    const bool inputExists = std::filesystem::exists(inputPath, error);
    if (error) {
        return makeVoidError(ErrorCode::kIOError, "cannot inspect input path: " + error.message());
    }
    if (!inputExists) {
        // openInputFile 缺失输入时给出更具体的错误；这里只做已存在两端的身份比较。
        return {};
    }

    const bool sameFile = std::filesystem::equivalent(inputPath, outputPath, error);
    if (error) {
        return makeVoidError(ErrorCode::kIOError,
                             "cannot compare input and output paths: " + error.message());
    }
    if (sameFile) {
        return makeVoidError(ErrorCode::kUsageError, "input and output paths must differ");
    }
    return {};
}

auto validateOutput(const std::filesystem::path& inputPath,
                    const std::filesystem::path& outputPath,
                    bool forceOverwrite) -> VoidResult {
    if (inputPath.empty() || outputPath.empty()) {
        return makeVoidError(ErrorCode::kUsageError, "input and output paths are required");
    }
    if (outputPath != "-") {
        std::error_code error;
        const bool exists = std::filesystem::exists(outputPath, error);
        if (error) {
            return makeVoidError(ErrorCode::kIOError,
                                 "cannot inspect output path: " + error.message());
        }
        if (!forceOverwrite && exists) {
            return makeVoidError(ErrorCode::kIOError,
                                 "output already exists: " + outputPath.string());
        }
    }
    return validateInputOutputDistinct(inputPath, outputPath);
}

}  // namespace fqc::commands::detail
