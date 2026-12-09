# Agent Note: portable Release 改为 fully static 单文件

Status: implemented

## Problem

[portable Release 静态链接 LLVM C++ runtime](2026-12-08-portable-release-cxx-runtime.md)
只消除了 `libc++` / `libc++abi` / `libunwind` 的动态依赖，仍把 glibc 当作宿主
系统基线。实测同一产物在 Ubuntu 24.04 可运行，在 Ubuntu 22.04 直接报
`GLIBC_2.38 not found`；而 libc++ 的 locale 实现需要 GNU 扩展接口，靠 feature-test
macro 降低 glibc 符号底线会失败。因此“继续动态 glibc、但兼容老 Linux”不是低成本
路线。

GitHub 托管 runner 也不提供一条干净的长期退路：Ubuntu 22.04 镜像没有预装 clang-18，
且该镜像本身进入弃用周期；Ubuntu 24.04 才有项目 CI 需要的 clang-18。只把构建机迁老，
既不能解决用户机器更老的问题，也会拖住 CI 工具链。

## Decision

- Linux + Clang + `FQC_PORTABLE=ON` 时，只给产品可执行文件 `fqc` 加
  `-static -Wl,--strip-all`。发布产物是无 ELF `INTERP` 的 fully static 单文件；
  测试、开发工具、sanitizer 与非 Linux 平台仍走普通动态链接路径。
- `scripts/check_portable_runtime.sh` 的验收从“拒绝动态 LLVM C++ runtime”升级为
  “拒绝任何动态解释器”：只要 `readelf -l` 出现 `INTERP` 即失败；`ldd` 只保留为
  诊断输出，因为在正确产物上它会报告 `not a dynamic executable`。
- CI 的 `release-build` job 在测试和静态性检查后，用固定 digest 的 Alpine/musl
  容器执行 `/fqc --version`；Release workflow 在同一 musl userland 中执行完整
  compress/verify/decompress/cmp round-trip。musl userland 没有 glibc，是“假便携”
  最直接的负环境。
- `THIRD_PARTY_NOTICES.md` 补齐 glibc/libm 的 LGPL-2.1-or-later 全文、源码与重建
  路径，以及 GCC Runtime Library Exception 3.1；`NOTICE` 明确 fully static Linux
  release 包含这些 runtime 对象。Release staging 生成 `RUNTIME_VERSIONS.txt`，记录
  构建侧 glibc、libgcc、clang 与 LLVM runtime 包版本，用于合规、CVE 回溯与重建对照。
- 接受静态 glibc 的安全更新责任：host 系统升级 glibc 不会修复已发布二进制，必须通过
  重新编译和新 Release 传递修复。当前程序不使用 NSS/userdb 网络查询；若未来新增这类
  功能，必须重新评估静态 glibc 的 NSS/iconv 约束。
- 发布产物在链接时裁剪符号。Release crash 诊断会失去本地符号表，但 portable 资产优先
  优化下载体积分发；需要诊断时可以从同一 tag 用源码重建未裁剪二进制。

## Alternatives considered

- **保留动态 glibc，只静态链接 LLVM C++ runtime** — 实现最简单，也已经验证过；
  但 Ubuntu 22.04 实测失败，发布契约被迫写成 glibc 2.38+。这与“下载即可运行”的
  轻量工具定位不符，只是把不可移植性从 LLVM runtime 移到 glibc。
- **降低 glibc 符号版本底线** — 试过用 feature-test macro 避开新符号；libc++ locale
  实现需要 `strtoll_l` / `strtoull_l` / `strtod_l` 等 GNU 扩展接口，构建失败。
  这条路不是简单改宏，而是要替换 runtime 功能。
- **把 CI/Release 迁到 Ubuntu 22.04 或更老构建机** — 能降低动态 glibc 底线，但
  Ubuntu 22.04 runner 没有预装 clang-18 并已进入弃用周期；长期看是把项目绑到更旧、
  更短寿命的 CI 基线。
- **pinned Zig + glibc 2.17 动态基线** — 曾在第三轮对抗性复审中完整实现并功能
  验证（22/22 测试、CentOS 7 round-trip、符号底线门禁全绿），但 54 MiB 真实语料
  交错 benchmark 暴露约 30% 压缩吞吐回退；归因到 `zig cc` 把 `-O3` 静默降级为
  `-O2` 且 thin-LTO 后端优化级别无控制通道，`-Xclang -O3` 透传修复端到端无效。
  已否决，证据与教训见 [rejected: Zig/glibc 发布工具链](../../rejected/process/2026-12-09-zig-glibc-portable-release.md)。
  该否决同时纠正了"musl 压缩慢 43%"的早期结论——那是同一 `-O2` 降级伪影。
- **改用 musl/libc++ 工具链（例如 Zig 的 `zig c++ -target x86_64-linux-musl`）** —
  许可证上更干净；Zig 0.17.1 能编译并运行一个 C++23 `<expected>` smoke。但完整项目
  还需要所有 Conan 依赖按 musl 重建，而 Conan 默认 package identity 不区分 glibc/musl，
  容易污染或误用缓存；Zig 获取还要求镜像签名验证或新的第三方 action 供应链。它值得
  作为未来专项，而不是在本次发布治理里半落地。
- **随包分发动态 runtime 或要求用户安装 runtime** — 前者需要 rpath、布局与升级策略，
  后者把工具链细节泄漏给终端用户；两者都背离单文件分发的目标。

## Consequences

- **收益**：发布契约从“glibc 2.38+ 且无 LLVM runtime 依赖”收窄为一个更简单的事实：
  Linux x86_64 fully static single-file artifact。无动态解释器、musl smoke 与 Release
  round-trip 都是自动化门禁，不靠维护者记忆。
- **代价**：二进制从 v0.2.1 动态产物约 1.99 MB 增至裁剪后的 3,465,552 bytes；未裁剪
  fully static 实验产物约 4.16 MB。裁剪符号降低 Release 现场可调试性。glibc/libgcc
  安全修复也必须随本项目重编译、重发布才会进入资产。
- **合规成本**：fully static glibc 引入 LGPL 静态链接义务，不能只写一句“MIT 项目”。
  当前用 `NOTICE`、`THIRD_PARTY_NOTICES.md`、公开源码/构建配方和 `RUNTIME_VERSIONS.txt`
  保守记录来源、授权与重建路径；这不等于消除未来发布时的审查责任。
- **兼容性**：不改压缩算法、公开 `.fqc` 格式、CLI、压缩结果或开发/测试目标链接方式；
  只改变 portable Release 产物的打包方式。v0.2.1 及更早资产不会被追溯修复，需要下一版
  Release 才会生效。
- **关系**：部分取代 [portable Release 静态链接 LLVM C++ runtime](2026-12-08-portable-release-cxx-runtime.md)
  的发布边界；那篇关于移除显式 `-lc++abi`、让 clang driver 选择 ABI runtime 的技术事实
  仍成立。两篇共同延续 [CI 门禁补全](2026-10-01-ci-gates-and-toolchain.md) 的可移植产物方向。
  第三轮对抗性复审中本方案曾被 pinned Zig 路线挑战并短暂翻转为动态 glibc 基线；
  性能实测否决挑战者后回本方案，挑战证据链完整记录在
  [rejected: Zig/glibc 发布工具链](../../rejected/process/2026-12-09-zig-glibc-portable-release.md)。

## Verification

- 干净副本和本地工作区的 `clang-release-portable` 构建均通过；ctest 22/22 通过。
- `build/clang-release-portable/src/fqc` 为 x86-64 statically linked stripped ELF，
  3,465,552 bytes；`ldd` 报告 `not a dynamic executable`，
  `scripts/check_portable_runtime.sh` 通过。
- compress → verify → decompress → `cmp` round-trip 通过。
- 固定 digest Alpine/musl 容器中 `/fqc --version` 与完整 round-trip 通过。
- 用 v0.2.1 已发布动态资产做负例时，新检查按预期失败并列出 `INTERP`。
