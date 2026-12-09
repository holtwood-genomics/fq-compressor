#!/usr/bin/env bash
# CMakeCache 记录了生成时的绝对源码/构建路径。仓库目录改名或搬移后继续复用
# 该 cache，ninja 会去旧路径重新配置，报出与实际原因无关的错误。

fqc_check_cmake_cache_path() {
    local build_dir="$1"
    local project_dir="$2"
    if [[ "$build_dir" != /* ]]; then
        build_dir="$project_dir/$build_dir"
    fi
    local cache="$build_dir/CMakeCache.txt"
    [[ -f "$cache" ]] || return 0

    local cached_source cached_build project_physical build_physical
    cached_source="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$cache" | head -1)"
    cached_build="$(sed -n 's/^CMAKE_CACHEFILE_DIR:INTERNAL=//p' "$cache" | head -1)"
    project_physical="$(cd "$project_dir" && pwd -P)"
    build_physical="$(cd "$build_dir" && pwd -P)"

    if { [[ -n "$cached_source" && "$cached_source" != "$project_physical" ]] ||
        [[ -n "$cached_build" && "$cached_build" != "$build_physical" ]]; }; then
        echo "Error: stale CMake cache in $build_dir" >&2
        echo "  cached source: $cached_source" >&2
        echo "  current source: $project_physical" >&2
        echo "  cached build dir: $cached_build" >&2
        echo "  current build dir: $build_physical" >&2
        echo "The build directory was generated before the repository was moved or renamed." >&2
        echo "Remove or move that build directory, then rerun the command; scripts do not delete it automatically." >&2
        return 1
    fi
}
