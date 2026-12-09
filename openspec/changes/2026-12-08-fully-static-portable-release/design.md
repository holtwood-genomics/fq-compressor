# Design: fully-static-portable-release

## 决策结构

发布产物可移植性有三个候选边界，本 change 的选型是第三轮对抗性审查的结论：

| 路线 | 性能 | 合规 | 宿主依赖 | 结论 |
|---|---|---|---|---|
| 动态 glibc + 静态 LLVM runtime | 无损 | 最轻 | glibc 2.38+ | 不可移植，否决 |
| pinned Zig + glibc 2.17 动态基线 | **回退约 30%** | 轻 | glibc 2.17+ | 实测否决（见下） |
| fully static glibc | 无损 | LGPL 义务 | 无 | **采用** |

## Zig 路线的性能否决证据

替代路线曾完整实现并验证功能（pinned Zig 0.17.1、`x86_64-linux-gnu.2.17` target、
glibc 符号底线检查、CentOS 7 round-trip 全通过），但 54 MiB 真实语料
（`corpus/SRR2962693_1.head200k.fastq`）上的交错 A/B benchmark 暴露性能回退：

- clang18 fully static：compress 中位数 0.574s；clang18 dynamic 对照：0.592s
  （dynamic 链接本身无惩罚，C/A=1.03）
- Zig/glibc dynamic：compress 中位数 0.74s（B/A=1.29）；输出字节与对照完全一致
  （archive sha256 相同），即回退不是正确性或格式差异

归因链：

1. `zig cc`/`zig c++` 会把调用方的 `-O3` 统一降级为 `-O2` 再传给 cc1
   （`-###` 输出实测：输入 `-O3`，cc1 收到 `-O2`）。这是 Zig 工具链的故意设计，
   不是配置错误。
2. thin LTO 的主要跨模块优化发生在链接期后端；Zig 自举 LLD 调用不接受
   `--lto-O3`（`error: unsupported linker arg`），LTO 后端优化级别无外部控制通道。
3. 试图用 `-Xclang -O3` 透传恢复 cc1 优化级别（实测 cc1 收到 `-O2 -O3`，按 cc1
   惯例后者生效），端到端重建后 benchmark 无改善（B/A 仍 1.29）——compile 期
   prelink pipeline 对 thin LTO 产物影响有限，链接期后端仍是瓶颈。
4.  musl 43% 惩罚的早期结论同属此测量伪影：该实验同样用 zig 编译，-O2 降级
   污染了 musl vs glibc 的归因。同优化级别下 musl 的真实惩罚约 5-7%（malloc
   实现差异），但 zig 工具链无法给出公平测量，也非可交付路线。

结论：Zig 作为高性能 C++ 项目的发布编译器，在其故意限制优化级别且不提供
覆盖通道的前提下不可接受。glibc 2.17 符号底线能力没有脱离 `zig cc` 的独立
提取路径，整条路线随之否决。

## 选定架构

```
clang-release-portable (FQC_PORTABLE=ON, IPO/LTO)
  └─ 产品目标 fqc 链接参数：-static -Wl,--strip-all -rtlib=compiler-rt -unwindlib=libunwind
       ├─ glibc/libm 静态链入（LGPL-2.1-or-later 义务 → THIRD_PARTY_NOTICES + 公开构建配方）
       ├─ LLVM libc++/libc++abi/compiler-rt/libunwind 静态链入（Apache-2.0 WITH LLVM-exception）
       └─ 测试/开发工具不动：-static 只作用于产品 executable target
```

- `-rtlib=compiler-rt` 是有意选择：避免把 GCC runtime 对象加入静态链接面，
  许可证 surface 收敛到 glibc(LGPL) + LLVM(Apache-2.0 exception) 两类。
- musl-only userland 是回归门禁而非目标平台特例：fully static 产物天然不依赖
  宿主 libc，Alpine 容器（无 glibc）是最强的动态依赖泄漏负环境。
- 静态性检查用 `readelf` 拒绝 `INTERP` 段，不依赖 `ldd`（检查器不应依赖宿主 loader）。

## 安全更新责任转移

fully static 把构建机 glibc 冻结进二进制：宿主 glibc 升级不再修复已发布资产。
对策不是回避而是可审计化——Release staging 生成 `RUNTIME_VERSIONS.txt`，记录构建侧
libc6/libgcc/clang/LLVM runtime 包版本；CVE 响应路径是重编译+新 Release，版本台账
让影响面可判定。这是本路线相对动态链接的真实代价，已在 README/building 文档明示。

## 拒绝的其余方案

- **musl fully static（Alpine 原生工具链）**：许可证最干净、体积小约 1.4 MB，但 musl
  malloc 在多线程分配密集型负载下有真实惩罚（同优化级别估计 5-7%），且需要新建
  容器化工具链供应链。对高性能定位不值得，留作未来专项评估。
- **静态链接但保留符号**：未裁剪 static 产物约 4.16 MB vs 裁剪后 3.47 MB；下载体积
  优先，诊断时从同一 tag 重建。
- **随包分发动态 runtime / rpath 包**：把 toolchain 细节泄漏给用户，背离单文件目标。

## 风险

- stripped 二进制 crash 现场符号化能力下降；接受，重建路径已文档化。
- glibc NSS/iconv 在静态链接下的已知约束：当前程序无 NSS/用户数据库/网络查询，
  无影响；新增此类功能时必须重新评估。
- LGPL 静态链接义务的履行依赖：公开全部源码与构建配方（用户可用修改版 glibc
  重建）、`RUNTIME_VERSIONS.txt` 版本台账、随资产分发的许可证文本。这是保守
  合规立场，不等于法律意见。
