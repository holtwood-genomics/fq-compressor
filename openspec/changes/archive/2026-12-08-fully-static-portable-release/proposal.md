# Change Proposal: fully-static-portable-release

## Metadata

- Status: `Implemented; pending review/archive`
- Repository: `holtwood-genomics/fq-compressor`
- Date: 2026-12-08
- Capability: `ci-quality` / release packaging compatibility
- Decision note: [.agents/notes/implemented/process/2026-12-08-fully-static-portable-release.md](../../../../.agents/notes/implemented/process/2026-12-08-fully-static-portable-release.md)
- Prior note: [.agents/notes/implemented/process/2026-12-08-portable-release-cxx-runtime.md](../../../../.agents/notes/implemented/process/2026-12-08-portable-release-cxx-runtime.md)

## Why

v0.2.1 Release 资产动态依赖 LLVM C++ runtime（`libc++`/`libc++abi`/`libunwind`），在未安装
LLVM runtime 的普通 Linux 机器上无法运行；第一阶段修复后仍要求宿主 glibc 2.38+。
下载即可运行的单文件工具不应把 toolchain 细节泄漏给终端用户。

本 change 采用 fully static 边界：Release 二进制把 glibc 与 LLVM runtime 全部静态链入，
宿主 libc 版本与已安装 runtime 包都不影响执行。该方案曾因子午线审查被质疑（glibc CVE
冻结、LGPL 静态链接合规），并完整实现过替代路线——pinned Zig + glibc 2.17 动态基线。
对抗性复审中的实测否决了替代路线：`zig cc` 会把 `-O3` 静默降级为 `-O2`，且其 thin-LTO
后端优化级别不接受外部控制（`-Xclang -O3` 透传修复在端到端 benchmark 上无效），54 MiB
真实语料上压缩吞吐回退约 30%（0.74s vs 0.57s 中位数，B/A=1.29）。对高性能压缩定位，
这是不可接受的工具链缺陷；fully static glibc 由此成为性能无损前提下的唯一落地路线。

## Changes

- `clang-release-portable` 对产品 `fqc` 目标使用
  `-static -Wl,--strip-all -rtlib=compiler-rt -unwindlib=libunwind`；测试与开发工具
  仍走普通链接路径。`-rtlib=compiler-rt` 使发布二进制不链入 GCC runtime 对象。
- `scripts/check_portable_runtime.sh` 检查 ELF 无 `INTERP` 段（readelf 静态解析，
  非 ELF 输入不会误判通过）；动态二进制负例按预期拒绝。
- CI `release-build` 在该 preset 下构建、测试并执行静态性检查；用固定 digest
  Alpine/musl 容器执行 `/fqc --version`。Release workflow 在同一 musl-only userland
  中执行完整 compress/verify/decompress/cmp round-trip。
- `NOTICE` / `THIRD_PARTY_NOTICES.md` 补齐 LLVM runtime（Apache-2.0 WITH LLVM-exception）
  与静态链入 glibc（LGPL-2.1-or-later 全文、源码与重建路径）声明；Release staging 生成
  `RUNTIME_VERSIONS.txt` 记录构建侧 runtime 包版本，供 CVE 回溯与重建对照。
- README、building docs、OpenSpec `ci-quality` spec 与项目平台契约同步为该兼容性边界。

## Scope

- 只改 portable Release 产物包装契约、CI/Release 门禁、许可证声明与文档。
- pinned Zig 工具链实验作为决策证据记录于决策笔记；仓库不保留该工具链的构建路径。

## Out of scope

- 不改压缩算法、公开 `.fqc` 格式、CLI、压缩结果或默认开发/测试链接方式。
- 不覆盖已发布的 v0.2.1 资产；不 commit、push、创建 PR、发布或打 tag。
- 不为 aarch64 增加预编译 Release。
- musl 原生工具链（Alpine clang 容器）路线不本批次实施；其 malloc 多线程性能惩罚
  与高性能定位的冲突需独立专项评估。

## Compatibility and rollback

- 新资产不再要求任何最低 glibc 版本或预装 LLVM runtime；Linux x86_64 内核即可运行，
  musl-only userland 无差异。
- glibc 安全修复不再由宿主系统承接：glibc CVE 修复必须通过本项目重新编译并发布新版
  资产传递。`RUNTIME_VERSIONS.txt` 是该责任的可审计载体。
- 当前程序不使用 NSS/用户数据库/网络查询，静态 glibc 的 NSS/iconv 约束无影响；若未来
  引入这类功能必须重新评估。
- 回滚路径是移除 `-static` 恢复动态链接；不影响 `.fqc` 数据格式。

## Approval

- 用户授权方向：`使用激进化但是有长期收益的方案`，随后要求继续对抗性审查并选择长期收益方案。
- 本文件记录 implemented 状态；归档仍待维护者复核。
