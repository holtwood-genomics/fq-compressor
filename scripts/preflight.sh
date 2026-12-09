#!/usr/bin/env bash
# scripts/preflight.sh - push 前本地预检：把 CI 的快速门禁在本地先跑一遍
#
# 分工定位：本地预检抓 90% 的低级问题（格式、语法、笔记、构建/测试回归），
# 避免 push 后等 CI 十几分钟才发现；GitHub CI 仍是权威合并门禁（sanitizer、
# fuzz、coverage、musl 容器、release-build 矩阵不在本地重复）。
#
# 用法：
#   ./scripts/preflight.sh           # 秒级检查 + clang-debug 增量构建与测试（默认）
#   ./scripts/preflight.sh --quick   # 只跑秒级检查（文档类改动时用）
#   ./scripts/preflight.sh --asan    # 默认套件 + clang-asan sanitizer 测试（较慢）

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(dirname "$SCRIPT_DIR")"
cd "$PROJECT_DIR"

MODE="default"
case "${1:-}" in
    ""|"--full") MODE="default" ;;
    --quick) MODE="quick" ;;
    --asan) MODE="asan" ;;
    -h|--help)
        echo "Usage: $0 [--quick|--asan]"
        echo ""
        echo "  (default)  fast checks + clang-debug incremental build & tests"
        echo "  --quick    fast checks only (seconds; for docs-only iterations)"
        echo "  --asan     default suite + clang-asan sanitizer tests (slow)"
        exit 0
        ;;
    *)
        echo "Error: unknown option '$1' (use --quick / --asan or no argument)" >&2
        exit 2
        ;;
esac

STEP=0
step() {
    STEP=$((STEP + 1))
    echo ""
    echo "=== [$STEP] $1 ==="
}

# --------------------------------------------------------------------------
# 秒级检查：按修复成本从低到高排列，fail-fast（set -e 自然终止）
# --------------------------------------------------------------------------

step "git diff --check（whitespace/conflict markers）"
# 相对 HEAD 检查工作区+暂存区的全部未提交内容；干净工作区为空操作
git diff --check HEAD --
# untracked 文本文件不在 diff 范围内，逐一用 --no-index 对照空文件检查；
# 无 untracked 或全部干净时静默通过
untracked_ws=0
while IFS= read -r -d '' f; do
    # --no-index 对任何有差异的文件都 exit 1（干净新文件亦然），
    # 因此按输出内容而非退出码判定；--check 只在 whitespace/conflict-marker
    # 问题存在时产生输出
    ws_out="$(git diff --no-index --check /dev/null -- "$f" 2>/dev/null || true)"
    if [[ -n "$ws_out" ]]; then
        printf '%s\n' "$ws_out" | head -3 >&2
        untracked_ws=1
    fi
done < <(git ls-files --others --exclude-standard -z)
if [[ "$untracked_ws" == "1" ]]; then
    echo "Error: untracked files contain whitespace/conflict-marker errors" >&2
    exit 1
fi

step "shell 语法（bash -n scripts/*.sh）"
for script in scripts/*.sh; do
    bash -n "$script"
done
echo "ok: all shell scripts parse"

step "workflow/action YAML 解析"
if python3 -c 'import yaml' 2>/dev/null; then
    python3 - <<'PY'
import glob
import yaml

for path in sorted(glob.glob('.github/workflows/*.yml') + glob.glob('.github/actions/*/action.yml')):
    with open(path, encoding='utf-8') as fh:
        yaml.safe_load(fh)
    print(f"ok: {path}")
PY
else
    echo "warning: python3 PyYAML not available; skipping YAML parse (CI still validates)" >&2
fi

step "CMakePresets.json JSON 解析"
python3 -c 'import json; json.load(open("CMakePresets.json"))' && echo "ok: CMakePresets.json"

step "clang-format（lint.sh format-check）"
./scripts/lint.sh format-check

step "决策笔记门禁（notes.sh verify）"
./scripts/notes.sh verify

if [[ "$MODE" == "quick" ]]; then
    echo ""
    echo "=== preflight (--quick) passed: fast checks only ==="
    exit 0
fi

# --------------------------------------------------------------------------
# 构建与测试：clang-debug 增量构建；干净机器上首次需要 Conan install
# （build.sh 会在缺失时打印带正确 settings 的补救命令）
# --------------------------------------------------------------------------

step "clang-debug 构建"
./scripts/build.sh clang-debug

step "clang-debug 测试"
./scripts/test.sh clang-debug

if [[ "$MODE" == "asan" ]]; then
    step "clang-asan sanitizer 构建+测试（较慢）"
    ./scripts/test.sh clang-asan
fi

echo ""
echo "=== preflight passed: local fast gates green; GitHub CI remains the authoritative gate ==="
