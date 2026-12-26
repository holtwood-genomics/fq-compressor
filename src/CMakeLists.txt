# =============================================================================
# src/CMakeLists.txt
# =============================================================================
# Source directory CMake configuration for fq-compressor
#
# This file defines the library targets and the main executable.
# =============================================================================

# =============================================================================
# Core Library (fqc_core)
# =============================================================================
# Contains the core compression/decompression logic, format handling, and
# algorithm implementations.

# Vendored htscodecs fqzcomp quality codec (BSD-3-Clause, see
# third_party/htscodecs/README.md). The C API stays private to fqc_core.
add_library(fqc_fqzcomp STATIC
    ${PROJECT_SOURCE_DIR}/third_party/htscodecs/fqzcomp_qual.c
    ${PROJECT_SOURCE_DIR}/third_party/htscodecs/utils.c
)
target_include_directories(fqc_fqzcomp PUBLIC
    ${PROJECT_SOURCE_DIR}/third_party/htscodecs
)
target_compile_features(fqc_fqzcomp PRIVATE c_std_11)
# Upstream C code is intentionally not held to this project's C++ warning set.
target_compile_options(fqc_fqzcomp PRIVATE -w)
target_link_libraries(fqc_fqzcomp PUBLIC Threads::Threads)
if(UNIX)
    target_link_libraries(fqc_fqzcomp PUBLIC m)
endif()

# Collect source files for the core library
set(FQC_CORE_SOURCES
    format/archive.cpp
    format/max_ratio.cpp
    format/quality_codec.cpp
    io/bounded_line_reader.cpp
    io/fastq_parser.cpp
    io/compressed_stream.cpp
    pipeline/compress_pipeline.cpp
    pipeline/decompress_pipeline.cpp
    pipeline/parallel_parse_pipeline.cpp
)

# Command sources
set(FQC_COMMAND_SOURCES
    commands/archive_engine.cpp
    commands/max_ratio_engine.cpp
    commands/output_support.cpp
    commands/output_validation.cpp
    commands/profile.cpp
)

# Create the core library
add_library(fqc_core STATIC ${FQC_CORE_SOURCES})

target_include_directories(fqc_core
    PUBLIC
        ${FQC_INCLUDE_DIR}
)

target_compile_features(fqc_core PUBLIC cxx_std_23)

# Link dependencies
target_link_libraries(fqc_core
    PUBLIC
        fmt::fmt
        ZLIB::ZLIB
        $<TARGET_NAME_IF_EXISTS:zstd::libzstd_shared>
        $<TARGET_NAME_IF_EXISTS:zstd::libzstd_static>
        xxHash::xxhash
        fqc_fqzcomp
)

# =============================================================================
# CLI Library (fqc_cli)
# =============================================================================
# Contains command-line interface logic and command implementations.

add_library(fqc_cli STATIC ${FQC_COMMAND_SOURCES})

target_include_directories(fqc_cli
    PUBLIC
        ${FQC_INCLUDE_DIR}
)

target_link_libraries(fqc_cli
    PUBLIC
        fqc_core
        CLI11::CLI11
)

# =============================================================================
# Main Executable (fqc)
# =============================================================================

add_executable(fqc main.cpp)

target_link_libraries(fqc
    PRIVATE
        fqc_cli
)

target_compile_definitions(fqc
    PRIVATE
        FQC_VERSION="${FQC_VERSION}"
)

# Portable Linux releases are fully static single-file artifacts: the binary carries
# glibc/LLVM runtimes itself, so neither the host glibc version nor installed LLVM
# runtime packages affect execution (a musl-only userland is the regression gate).
# `-static` applies only to the product executable, never to tests or dev tools.
# Strip the distribution binary at link time: portable artifacts optimize for
# download size, while local debug/ASan/TSan builds keep their symbol tables.
# `-rtlib=compiler-rt -unwindlib=libunwind` keep the statically linked runtime
# surface on LLVM components (Apache-2.0 WITH LLVM-exception) instead of adding
# GCC runtime objects to the glibc LGPL surface.
if(FQC_PORTABLE AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    target_link_options(fqc PRIVATE
        -static
        -Wl,--strip-all
        -rtlib=compiler-rt
        -unwindlib=libunwind
    )
endif()

target_include_directories(fqc
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${FQC_INCLUDE_DIR}
)

# =============================================================================
# Installation
# =============================================================================

# The installed product surface is the CLI executable only. The static targets above are internal
# build and test boundaries and are not exported as a C++ package.
install(TARGETS fqc
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT Runtime
)
