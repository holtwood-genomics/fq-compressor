#!/usr/bin/env bash
# scripts/lint.sh - 代码质量检查脚本

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(dirname "$SCRIPT_DIR")"

resolve_cmake_build_dir() {
    local build_dir="$PROJECT_DIR/build/$2"
    if [ -f "$build_dir/$3" ]; then echo "$build_dir"
    elif [ -f "$build_dir/build/Debug/$3" ]; then echo "$build_dir/build/Debug"
    elif [ -f "$build_dir/build/Release/$3" ]; then echo "$build_dir/build/Release"
    else echo "$build_dir"; fi
}

ACTION="${1:-lint}"
PRESET="${2:-clang-debug}"

# 查找所有源文件（含测试，用于格式检查）
find_all_sources() {
    find "$PROJECT_DIR/src" "$PROJECT_DIR/include" "$PROJECT_DIR/tests" "$PROJECT_DIR/tools" \
        \( -name "*.cpp" -o -name "*.h" -o -name "*.hpp" \) \
        -not -path "*/build/*" 2>/dev/null || true
}

# 查找生产 translation units（项目头文件通过 header filter 检查）。
# 只扫 src/：tools/ 是开发期实验工具（不安装、不进发布产物），实验代码按
# 演进速度重写，不以生产门禁约束；CI 的 clang-tidy 门禁同样只覆盖 src/。
# 格式检查（find_all_sources）仍覆盖 tools/。
find_lint_sources() {
    find "$PROJECT_DIR/src" -name "*.cpp" \
        -not -path "*/build/*" 2>/dev/null || true
}

# 检测 clang-format 版本
# 固定使用 clang-format-18 以与 CI（.github/workflows/ci.yml 装的是 clang-format-18）
# 保持一致；18 与 21 在部分返回类型换行策略上输出不同，混用会导致 CI 反复失败。
detect_clang_format() {
    if command -v clang-format-18 &> /dev/null; then
        echo "clang-format-18"
    elif command -v clang-format &> /dev/null; then
        # 回退到裸 clang-format 时至少喊一声：18 与 19/21 在返回类型换行策略上
        # 输出不同，用错版本本地全绿、CI 全红（历史上已发生过）。
        local version
        version=$(clang-format --version 2>/dev/null | grep -oE '[0-9]+\.[0-9]+\.[0-9]+' | head -1)
        case "$version" in
            18.*) ;;
            *)
                echo "Warning: 使用的是 clang-format ${version:-unknown}，CI 固定 18.x；" >&2
                echo "         格式化结果可能与 CI 不一致，建议安装 clang-format-18。" >&2
                ;;
        esac
        echo "clang-format"
    else
        echo "Error: clang-format not found" >&2
        exit 1
    fi
}

# 检测 clang-tidy 版本
# 固定使用 clang-tidy-18 以与 CI（ci.yml 的 clang-tidy job 装 clang-tidy-18）
# 保持一致：不同版本的检查集与告警存在差异，"本地干净 ≠ CI 干净"会让门禁
# 失去可预期性（clang-format 已同理由 18 锚定）。
detect_clang_tidy() {
    if command -v clang-tidy-18 &> /dev/null; then
        echo "clang-tidy-18"
    elif command -v clang-tidy &> /dev/null; then
        echo "clang-tidy"
    else
        echo "Error: clang-tidy not found" >&2
        exit 1
    fi
}

CLANG_FORMAT=""
CLANG_TIDY=""

case $ACTION in
    format)
        CLANG_FORMAT=$(detect_clang_format)
        echo "Formatting code with $CLANG_FORMAT..."
        mapfile -t sources < <(find_all_sources)
        if [ ${#sources[@]} -gt 0 ]; then
            "$CLANG_FORMAT" -i "${sources[@]}"
            echo "Done. Formatted ${#sources[@]} files."
        else
            echo "No source files found."
        fi
        ;;
    format-check)
        CLANG_FORMAT=$(detect_clang_format)
        echo "Checking format with $CLANG_FORMAT..."
        mapfile -t sources < <(find_all_sources)
        if [ ${#sources[@]} -gt 0 ]; then
            "$CLANG_FORMAT" --dry-run --Werror "${sources[@]}"
            echo "Format check passed."
        else
            echo "No source files found."
        fi
        ;;
    lint)
        CLANG_TIDY=$(detect_clang_tidy)
        echo "Running $CLANG_TIDY..."
        BUILD_DIR=$(resolve_cmake_build_dir "$PROJECT_DIR" "$PRESET" compile_commands.json)
        if [ ! -f "$BUILD_DIR/compile_commands.json" ]; then
            echo "Error: compile_commands.json not found in $BUILD_DIR"
            echo "Please run './scripts/build.sh $PRESET' first."
            exit 1
        fi
        mapfile -t sources < <(find_lint_sources)
        if [ ${#sources[@]} -eq 0 ]; then
            echo "No source files found."
            exit 0
        fi
        # 每核一个 clang-tidy 进程并行分析（串行全量在 CI 上多花数倍时间）；
        # 检查集/头文件过滤/系统头开关的唯一事实源是 .clang-tidy 配置，
        # 告警即错误由其中的 WarningsAsErrors='*' 保证。任一文件失败时
        # xargs 以 123 退出，整体保持失败（门禁语义）。输出按文件收集后
        # 打印，告警自带文件路径，定位不受并行影响。
        export FQC_CT_BIN="$CLANG_TIDY" FQC_CT_BUILD="$BUILD_DIR"
        rc=0
        printf '%s\0' "${sources[@]}" | xargs -0 -P "$(nproc 2>/dev/null || echo 4)" -n 1 sh -c '
            out=$("$FQC_CT_BIN" -p "$FQC_CT_BUILD" --quiet "$1" 2>&1)
            ec=$?
            printf "%s\n" "$out" | sed -E \
                -e "/^[0-9]+ warnings generated\.$/d" \
                -e "/^Suppressed [0-9]+ warnings/d" \
                -e "/^$/d"
            exit "$ec"
        ' _ || rc=$?
        if [ "$rc" -ne 0 ]; then
            echo "Error: clang-tidy 报告告警/错误（.clang-tidy 设 WarningsAsErrors='*'）" >&2
            exit 1
        fi
        echo "Lint check passed."
        ;;
    all)
        "$0" format-check "$PRESET"
        "$0" lint "$PRESET"
        ;;
    *)
        echo "Usage: $0 {format|format-check|lint|all} [preset]"
        echo ""
        echo "Commands:"
        echo "  format       - Format all source files in place"
        echo "  format-check - Check formatting without modifying files"
        echo "  lint         - Run clang-tidy static analysis"
        echo "  all          - Run format-check and lint"
        echo ""
        echo "Preset:"
        echo "  Optional for lint/all, defaults to clang-debug"
        exit 1
        ;;
esac
