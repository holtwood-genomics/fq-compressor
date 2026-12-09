# Agent Note: portable Release 静态链接 LLVM C++ runtime

Status: implemented

> 发布边界已被 [fully static portable Release](2026-12-08-fully-static-portable-release.md)
> 部分取代：当前 Release 不再保留动态 glibc 基线。本篇仍保留移除显式 `-lc++abi`
> 与 libc++ runtime 链接机制的原始依据。

## Problem

`clang-release-portable` 只解决了 `-march=native` 造成的 CPU 指令集不可移植，
没有解决 C++ runtime 不可移植。v0.2.1 Release 资产实测仍动态依赖
`libc++.so.1`、`libc++abi.so.1` 与 `libunwind.so.1`；这些不是普通 glibc
Linux 发行版的默认安装组件。CI 与发布机的 smoke test 看不到该问题，因为
构建环境本身安装了 libc++。

显式 `-lc++abi` 进一步放大了修复难度：它会绕开 clang driver 对
`-static-libstdc++` 的 runtime 组合处理，使发布产物即使带静态链接参数也
仍绑定动态 ABI runtime。

## Decision

- Linux + Clang + `FQC_PORTABLE=ON` 时，只给产品可执行文件 `fqc` 加
  `-static-libstdc++`。该参数沿用 GCC 兼容命名，但在 libc++ 工具链下由
  clang driver 选择静态 libc++ / libc++abi；测试、开发工具与非 Linux 平台
  不改链接方式。
- 从 clang preset 的显式 linker flags 移除 `-lc++abi`，让 clang driver 按
  `-stdlib=libc++` 自动选择 ABI runtime。显式库名不是必要的 ABI 固定手段。
- 新增 `scripts/check_portable_runtime.sh`，用 `ldd` 拒绝动态
  `libc++` / `libc++abi` / `libunwind`；`ci.yml` 的
  `release-build` job 与 `release.yml` 上传前 staging 共用该检查。glibc、
  libm、`libgcc_s` 与 ld-linux 仍是允许的 Linux 系统基线。
- `THIRD_PARTY_NOTICES.md` 补充 LLVM libc++ / libc++abi 的
  Apache-2.0 WITH LLVM-exception 声明；同时补上 vendored htscodecs 子集此前
  遗漏的 BSD-3-Clause / public-domain parts 声明。

## Alternatives considered

- **完全静态链接（`-static`）** — 实验产物约 4.0 MB，能在 Ubuntu 22.04
  container 完成 compress/verify/decompress round-trip，确实是最强的单文件
  可移植方案；但它把 glibc 安全更新从系统包管理转移到本项目发布节奏，增加
  LGPL 静态链接声明/relinking 材料负担，并让未来 NSS、字符集或 `dlopen` 类
  依赖变成隐蔽发布风险。当前选择较窄但清楚的 glibc 2.38+ 基线。
- **保持动态 libc++，要求用户安装 runtime** — 与 README 的“下载二进制即可
  运行”契约冲突，也把工具链实现细节泄漏给终端用户。
- **随包分发 `libc++.so` / `libc++abi.so`** — 需要 rpath、资产布局和升级
  策略，比一个单文件 Release 的运维面更大；个人项目的首要约束是下载后低
  摩擦运行。
- **改用 libstdc++ 发布** — 可避免 libc++ runtime 依赖，但会制造开发/测试
  （libc++）与发布（libstdc++）两套 ABI 行为；项目既有决策是 clang + libc++，
  不值得为发布单独分叉。

## Consequences

- **收益**：Release 资产在普通 glibc Linux 环境不再要求预装 LLVM C++
  runtime；runtime 闭包成为每提交 CI 与发布前共同门禁，而不是只在维护者
  机器上偶发检查。
- **代价**：Release 二进制约增加 0.3 MB（实验构建约 2.7 MB → 3.0 MB）；
  需要随资产继续分发第三方许可证文本。`libgcc_s` 仍动态链接，因为它是
  Linux 编译器 runtime 基线的一部分，不属于本次要消除的 LLVM libc++ 依赖。
- **兼容性**：不改 `.fqc` 格式、CLI、压缩结果或测试/开发目标链接方式；
  只改变 portable Release 产物的 runtime packaging。
- **关系**：延续 [CI 门禁补全](2026-10-01-ci-gates-and-toolchain.md) 中
  “可移植产物”的方向；那篇解决 CPU 指令集与 Release-only 编译，本篇补上
  runtime 闭包这一遗漏维度。

## Verification

- 干净临时副本按 README/构建文档的 Conan + CMake 路径完成
  `clang-release-portable` 构建；ctest 22/22 通过。
- `ldd build/clang-release-portable/src/fqc` 不再出现
  `libc++` / `libc++abi` / `libunwind`；`check_portable_runtime.sh` 通过。
  用 v0.2.1 已发布资产做负例时，该脚本按预期拒绝三条 LLVM runtime 依赖。
- Release smoke 路径（compress → verify → decompress → round-trip diff）通过；
  当前 portable 二进制 3,055,992 bytes。
- 同一动态 glibc 产物在 ubuntu:24.04 container 可执行，在 ubuntu:22.04
  container 按预期报 `GLIBC_2.38 not found`；因此发布契约明确为 glibc 2.38+，
  不伪装成全版本 Linux 兼容。
