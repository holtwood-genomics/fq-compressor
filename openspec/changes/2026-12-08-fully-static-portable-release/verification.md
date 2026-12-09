# Verification: fully-static-portable-release

- Status: `Completed (implementation scope); pending maintainer review/archive`
- Date: 2026-12-09
- Scope: portable Release packaging and gates only; no `.fqc` format or CLI changes.

## Requirement -> Evidence Matrix

| Requirement | Evidence | Result |
|---|---|---|
| Product executable is fully static | `file` reports x86-64 statically linked stripped ELF; `ldd` reports `not a dynamic executable` | passed |
| No dynamic interpreter is allowed | `./scripts/check_portable_runtime.sh build/clang-release-portable/src/fqc` passed: fully static x86-64 ELF, no `INTERP` | passed |
| Dynamic binary is rejected | `/bin/ls` negative test fails with `INTERP` diagnostic and `ldd` detail | passed |
| Functionality is unchanged | host compress → verify → decompress → `cmp` passed; `clang-release-portable` 22/22 tests passed | passed |
| Musl-only userland compatibility | fixed-digest Alpine container full compress/verify/decompress/`cmp` round-trip passed | passed |
| Licensing surface is documented | `THIRD_PARTY_NOTICES.md` carries LGPL-2.1 full text + rebuild path for glibc, LLVM exception text; `NOTICE` describes fully static contents | passed |
| Alternative toolchain rejection is evidence-backed | 54 MiB corpus interleaved A/B benchmark: zig/glibc dynamic 0.740s vs clang18 static 0.574s median (B/A=1.29); byte-identical archive sha256 | passed |

## Commands

| Command | Status | Summary |
|---|---|---|
| `./scripts/test.sh clang-release-portable` | passed | 22/22 tests, 0 failed |
| `./scripts/check_portable_runtime.sh build/clang-release-portable/src/fqc` | passed | no `INTERP`; fully static ELF |
| `./scripts/check_portable_runtime.sh /bin/ls` | rejected as expected | `INTERP` + `ldd` diagnostics, exit 1 |
| host round-trip with `tests/fixtures/sequential-v2/input_se.fastq` | passed | byte-identical `cmp` |
| Alpine/musl container round-trip with fixed digest | passed | byte-identical `cmp` |
| `./scripts/notes.sh verify` | passed | 39 notes tree/format/links |
| Python YAML parse of CI/release workflows | passed | both files parse |
| `bash -n` on changed shell scripts | passed | no syntax errors |

## 对抗性复审中否决 Zig 路线的 benchmark 摘要

| binary | compress median (6 轮交错) | 比例 |
|---|---|---|
| clang18 fully static glibc (A) | 0.574s | 基线 |
| clang18 dynamic 对照 (C) | 0.592s | C/A=1.03 |
| zig clang22 glibc2.17 dynamic (B) | 0.740s | B/A=1.29 |

- 语料：`corpus/SRR2962693_1.head200k.fastq`（56,577,790 bytes）
- 输出一致性：A/B archive sha256 均为 `e3009f0576fd677e94280df1dbd6b1c3a76b219917b9c1667fa4b31dd8d4ba8a`
- 归因：`-###` 实测 `zig c++` 将 `-O3` 降级为 `-O2` 喂给 cc1；`-Xclang -O3` 透传修复
  端到端无效（thin-LTO 链接期后端优化级别无控制通道，`--lto-O3` 被 zig 拒绝）

## Notes

- 该验证不修改已发布 v0.2.1 资产；下一版 Release 才会使用新门禁产物。
- Zig 工具链的构建路径（wrapper、Conan profile、install 脚本）已从仓库移除；
  完整证据链保留在 `.agents/notes/rejected/process/2026-12-09-zig-glibc-portable-release.md`。
