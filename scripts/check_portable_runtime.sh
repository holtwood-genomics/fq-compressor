#!/usr/bin/env bash
# scripts/check_portable_runtime.sh - 检查 Linux 发布二进制是真正 fully static
#
# clang-release-portable 的发布契约是 fully static 单文件：glibc 与 LLVM runtime
# 都静态链入，宿主 libc 版本与已安装 runtime 包都不影响运行（musl-only userland
# 是回归门禁）。任何 INTERP 段都意味着动态依赖泄漏进发布产物。这里不用 ldd：
# readelf 只做静态检查，避免检查器本身依赖宿主 loader 行为；ldd 仅作诊断输出。

set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "Usage: $0 <binary>" >&2
    exit 2
fi

BINARY="$1"

if [[ ! -x "$BINARY" ]]; then
    echo "Error: binary not executable: $BINARY" >&2
    exit 2
fi

if ! command -v readelf >/dev/null 2>&1; then
    echo "Error: readelf is required for the Linux portable-runtime check" >&2
    exit 2
fi

if ! ELF_HEADER="$(readelf -Wh "$BINARY" 2>&1)"; then
    echo "Error: readelf cannot parse binary as ELF: $BINARY" >&2
    printf '%s\n' "$ELF_HEADER" >&2
    exit 2
fi

if ! grep -q 'Class:.*ELF64' <<<"$ELF_HEADER" || ! grep -q 'Machine:.*X86-64' <<<"$ELF_HEADER"; then
    echo "Error: portable release artifact must be an x86-64 ELF64 binary" >&2
    exit 1
fi

if ! PROGRAM_HEADERS="$(readelf -Wl "$BINARY" 2>&1)"; then
    echo "Error: readelf cannot parse ELF program headers: $BINARY" >&2
    exit 2
fi
if grep -q 'INTERP' <<<"$PROGRAM_HEADERS"; then
    echo "Error: portable binary must be fully static, but it has a dynamic interpreter:" >&2
    grep -A1 'INTERP' <<<"$PROGRAM_HEADERS" | grep -o '/[^]]*' | head -1 >&2 || true
    if command -v ldd >/dev/null 2>&1; then
        ldd "$BINARY" 2>&1 | sed 's/^/  ldd: /' >&2 || true
    fi
    exit 1
fi

echo "portable runtime check passed: $BINARY is a fully static x86-64 ELF (no INTERP)"
