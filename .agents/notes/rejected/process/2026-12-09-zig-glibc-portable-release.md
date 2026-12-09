# Agent Note: pinned Zig + glibc 2.17 动态基线发布工具链

Status: rejected — `zig cc` 静默降级 `-O3` 为 `-O2` 且 thin-LTO 后端优化级别不可控，压缩吞吐回退约 30%

## Problem

fully static glibc 方案有两个真实代价：glibc CVE 修复被冻结进发布二进制（必须本项目
重发才能传递），以及 LGPL 静态链接合规负担。pinned Zig 工具链（内置 clang/libc++）的
`x86_64-linux-gnu.2.17` target 看起来能同时解决两者：glibc 保持动态链接（宿主承接
安全更新），符号兼容性底线变为可机械检查的发布契约，musl 之外的 glibc 发行版
覆盖到 CentOS 7 时代。

## Proposal

用 pinned Zig 0.17.1（tarball SHA-256 校验）替代系统 clang 构建 Release：
Zig wrapper 固定 `x86_64-linux-gnu.2.17` target，LLVM libc++/compiler-rt/libunwind
静态链入，glibc 动态链接；Conan 用 `compiler.libc`/`compiler.toolchain` 自定义设置
区分 ABI；runtime 门禁检查 NEEDED 白名单与版本化 glibc 符号 ≤2.17。

该方案曾完整实现并功能验证通过：22/22 测试、CentOS 7（glibc 2.17）容器
compress/verify/decompress/cmp round-trip、runtime 门禁全部绿灯。

## Alternatives considered

- **fully static glibc（最终采用）**：性能无损，合规负担可用公开源码+构建配方+
  `RUNTIME_VERSIONS.txt` 台账履行；CVE 冻结是可审计的明示代价。
- **`-Xclang -O3` 透传修复**：cc1 实测收到 `-O2 -O3`（后者生效），但端到端重建后
  benchmark 无改善——thin LTO 的主要跨模块优化在链接期后端执行，Zig 自举 LLD
  调用拒绝 `--lto-O3`（`error: unsupported linker arg`），后端优化级别无控制通道。
- **提取 Zig 的 glibc 版本化能力给系统 clang 用**：Zig 的 glibc target 实现内嵌于
  zig binary（按需编译 stub/启动对象），没有独立 sysroot 提取路径。
- **musl fully static**：早期实验中 musl 比 glibc 慢 43% 的结论被本次审查证伪——
  那是同一 `-O2` 降级伪影。同优化级别下 musl 真实惩罚估计 5-7%（malloc 实现），
  但 zig 工具链无法给出公平测量；Alpine 原生工具链路线留作独立专项。

## Acceptance criteria

- 54 MiB 真实语料（`corpus/SRR2962693_1.head200k.fastq`）交错 A/B benchmark，
  compress 中位数不低於 clang18 fully static 对照的 95%。

## Risks

实测（6 轮交错、各自 warmup、中位数）：

| binary | compress 中位数 | 备注 |
|---|---|---|
| clang18 fully static glibc (A) | 0.574s | 基线 |
| clang18 dynamic 对照 (C) | 0.592s | C/A=1.03，dynamic 链接本身无惩罚 |
| zig clang22 glibc2.17 dynamic (B) | 0.740s | **B/A=1.29，B/C=1.25** |

输出字节完全一致（archive sha256 相同），排除正确性/格式因素。归因链：
`-###` 实测证实 `zig c++` 把 `-O3` 改写为 `-O2` 传给 cc1（Zig 故意设计，非配置
错误）；`-Xclang -O3` 透传修复在端到端 benchmark 无效，因为 thin-LTO 链接期后端
才是跨模块优化主力，而 Zig 不接受 `--lto-O3`。对高性能压缩定位，约 30% 吞吐
回退不可接受，且修复路径依赖未文档化的 toolchain 内部行为，hack 链无上游承诺。

**教训**：评估替代工具链时，功能验证（测试通过、容器 round-trip）先于性能测量
绿灯会让人误以为路线可行——`-O` 级别降级不产生任何构建警告。以后对发布工具链
变更，benchmark 必须与功能验证同批进行，且要对比 compiler `-###` 的实际 cc1 flags。
