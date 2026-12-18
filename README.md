# fq-compressor

用 C++23 实现的流式 FASTQ 压缩工具。它把 ID、序列和质量值分列编码，生成带完整性校验的 `.fqc` 归档；设计重点是内存有界、适合接入管道、失败时明确报错。

## 先确认格式

本仓库实现 `fqc-sequential/v2`。[fq-compressor-rust](https://github.com/holtwood-genomics/fq-compressor-rust) 实现的是另一套 `fqc-indexed/v2`。两者都叫 `fqc`、都用 `.fqc` 后缀，但 magic 和字节布局不同，**不能互相解码**。

读取方不能凭扩展名判断格式，必须检查 archive magic。两个实现同时安装时，也请用 `which fqc` 确认实际调用的二进制。

## 安装

Linux x86_64 可以直接下载 Release 单文件：

```bash
curl -LO https://github.com/holtwood-genomics/fq-compressor/releases/latest/download/fqc
curl -LO https://github.com/holtwood-genomics/fq-compressor/releases/latest/download/SHA256SUMS
sha256sum -c --ignore-missing SHA256SUMS
chmod +x fqc
./fqc --version
```

从 v0.2.2 起，Release 二进制是完全静态链接的单文件，不依赖宿主 glibc 或 LLVM runtime。代价是宿主系统的 glibc 安全更新不会自动作用到已发布二进制，需要等待项目发布新版。

从源码构建需要 clang-18 + libc++、CMake 3.28+、Conan 2.x 和 Ninja：

```bash
git clone https://github.com/holtwood-genomics/fq-compressor.git
cd fq-compressor
./scripts/build.sh clang-release
```

ARM64 和完整工具链要求见 [docs/building.md](docs/building.md)。

## 使用

下面示例假设 `fqc` 已在 `PATH` 中；源码构建的二进制在 `build/clang-release/src/fqc`。

```bash
fqc compress   -i reads.fastq.gz -o reads.fqc
fqc decompress -i reads.fqc      -o out.fastq
fqc verify     reads.fqc

# 双端
fqc compress   -i R1.fastq.gz -2 R2.fastq.gz -o paired.fqc
```

完整参数见 `fqc --help`。

## 压缩方式

- ID、序列和质量值分成三条独立字节流，分别用 Zstd level 1 压缩
- 大写 A/C/G/T 用 2-bit 打包；其他 IUPAC 符号和小写碱基用原字节加位置增量保留
- 质量值不做有损变换
- 长度、计数和位置增量使用 LEB128 varint
- 全局头、帧逻辑流和 footer 使用三层 XXH64 做完整性校验

无损承诺只覆盖 LF-only 的规范 FASTQ。CRLF 会规范化为 LF；字段内容恰好以单个 `\r` 结尾时也无法逐字节往返。缺 `+` 行、sequence/quality 长度不一致、超长单行等畸形输入会拒绝处理。算法细节见 [ALGORITHM.md](ALGORITHM.md)。

## 并行和内存

压缩是多帧并行流水线，解压是其镜像：

```text
压缩: parser 切块 -> encoder 并行编码 -> 保序写盘
解压: reader 读帧 -> decoder 并行解码 -> 保序校验写出
```

默认内存预算 16 GiB，最低 64 MiB。截断、未知版本、校验失败或内存超限都会直接失败；覆盖已有输出必须显式加 `--force`。架构和字节布局见 [ARCHITECTURE.md](ARCHITECTURE.md)。

## 性能

当前合成 realistic baseline（2026-11-06，commit `513b9f9`，16 GiB 预算、64 MiB 目标帧、5 次中位数）：

| 数据 | 输入 | 压缩 | 解压 | 压缩比 |
|---|---:|---:|---:|---:|
| Illumina 150 bp | 502.61 MiB | 341.91 MiB/s | 353.95 MiB/s | 3.33× |
| Illumina 150 bp | 1005.22 MiB | 331.75 MiB/s | 410.29 MiB/s | 3.33× |
| ONT 20 kbp | 1024.03 MiB | 317.03 MiB/s | 616.88 MiB/s | 2.63× |

这些数字只适用于同一测量口径，不代表所有真实数据。真实语料和完整 benchmark 台账见：

- [docs/benchmarks.md](docs/benchmarks.md)
- [docs/real-corpus.md](docs/real-corpus.md)

## 和最高压缩比实验的关系

默认 CLI 是快速流式模式，不追求极限压缩比。仓库里另有实验性格式族 `fqc-max/v1` 和 `fqc-max-ref/v1`；入口是 `max-compress` / `max-decompress` / `max-verify` 与参考压缩开发工具 `fqc_ref_archive`，不改变默认 `fqc-sequential/v2` 格式。

目前最高实验结果是在真实 WGS R1/R2 头部切片、完整 hg38 参考和 PAF sidecar 下达到 22.646× raw。参考和 PAF 不计入归档大小，因此不能把它当作完整 30× WGS 数据集的成品压缩比。背景、边界和未完成事项见：

- [max-ratio 一页纸总结](docs/max-ratio-one-pager.md)
- [max-ratio 逐阶段实测台账](docs/max-ratio-baselines/)
- [max-ratio 设计](docs/max-ratio-design.md)
- [参考压缩开发工具](tools/ref_archive/README.md)

## 已知限制

- 不支持随机访问、区间提取、有损压缩或重排 read 顺序
- 只支持 FASTQ
- 归档帧大小受压缩时的 `--memory-limit` 影响；用明显更低的预算解码高预算归档可能失败
- 参考压缩原型仍不支持完整 BAM/CRAM、内置 mapper、伪基因组和最终逐字节保真格式

## 文档

- [构建与工具链](docs/building.md)
- [算法说明](ALGORITHM.md)
- [架构说明](ARCHITECTURE.md)
- [压缩调研](docs/fastq-compression-survey.md)
- [路线图](docs/roadmap.md)
- [变更记录](CHANGELOG.md)
- [贡献指南](CONTRIBUTING.md)
- [安全上报](SECURITY.md)

## 许可证

[MIT](LICENSE)。

## 相关项目

- [fq-compressor-rust](https://github.com/holtwood-genomics/fq-compressor-rust)：Rust 块索引实现，格式不同、互不兼容
- [fastq-tools](https://github.com/holtwood-genomics/fastq-tools)：C++23 FASTQ 质控工具
- [minibwa-rust](https://github.com/holtwood-genomics/minibwa-rust)：Rust 短读比对器
