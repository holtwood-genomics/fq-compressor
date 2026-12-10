# Agent Note: KISS 审计删除无消费方死代码

Status: implemented

## Problem

一次全量源码审计（约 7.4k 行生产代码逐文件通读 + 逐符号消费方核实）发现若干
只有测试或没有消费方的实现，互为彼此存在的理由：

1. **`GzipStreamBuf` 的 move 语义**：move ctor/赋值约 50 行 + 两个专项测试约 100 行，
   但生产没有任何路径 move 这个 streambuf——`CompressedInputStream` 用
   `make_unique` 构造后持有指针，自身也显式禁用 move。move 的正确性负担
   （转移半消费取区，`docs/postmortems/2026-07-13-gzip-streambuf-move-loss.md`
   的根因）是为一个不存在的操作支付的。
2. **`detectCompressionFormatFromExtension`**：全仓唯一消费方是
   `CompressedInputStream` 构造里「文件恰好 1 字节」的回退分支（`ratio_probe`
   里还有一份复制粘贴的同款）。1 字节文件不可能是合法 gzip（最小空 member
   约 20 字节），回退只决定垃圾输入报 gzip 错还是 FASTQ 格式错，诊断价值为零。
   `docs/reviews/2026-07-24-architecture-review.md` 的 F-4 当时已判定其冗余，
   只删了双重扩展名分支而保留了函数本体——属于未竟的清理。
3. **零散死代码**：`FastqParser::lineNumber()`（全仓零消费方）、`recordNumber()`
   及 `recordNumber_` 成员（仅测试断言）、`ReadRecord::length()`（全仓零消费方）、
   死枚举值 `CompressionFormat::kUnknown`（探测函数从不产生，只作成员占位初值）、
   `main.cpp` 重复定义的 `kMaxCompressDefaultBlockBases`/`kMaxCompressDefaultZstdLevel`
   （与 `format/max_ratio.h` 的 `kMaxDefault*` 双份事实源）。

## Decision

删除上述全部条目，净删 175 行（13 增 / 188 减）：

- `GzipStreamBuf` 改为显式 non-copyable + non-movable，与 `CompressedInputStream`
  已有的 immobile 约定对齐；move-loss postmortem 的教训由「操作不存在」在编译期
  强制执行，而不是靠 move 实现里正确使用 `setg`。类保持 public——解压行为测试
  直接构造它，但头文件注释不再提 move。
- 扩展名探测函数、`CompressedInputStream` 的 1 字节回退分支、`ratio_probe` 的
  复制款、`kUnknown` 枚举值一并删除；`format_` 成员初值改 `kNone`。
- `main.cpp` 的 max 系列默认值改用 `format::kMaxDefaultBlockBases` /
  `format::kMaxDefaultZstdLevel` 规范常量，并补 `fqc/format/max_ratio.h` 直接 include。

**评估后明确保留**（防重走）：

- **流水线遥测**（`StageTimings`/`QueueStats`/`makeTelemetry`，约 350 行）：审计中
  最大的复杂度集中点，但「吞吐量可量化」是 ARCHITECTURE.md 四目标之一，且
  [2026-11-06 统一遥测笔记](../architecture/2026-11-06-unified-pipeline-results-and-telemetry.md)
  刚刻意收敛过；对以并发流水线为学习核心的项目，它就是实验测量装置本身。
- **`ArchiveWriter::writeFrame` / `ArchiveReader::readFrame`**：无生产消费方但测试
  大量使用，本身是薄封装（encode+compress+write / read+decode 的顺序组合），
  删除会逼格式测试改道流水线，得不偿失。
- **`InFlightLimiter` owner 保留 credit**：重新推导过死锁场景——快 parser 的帧
  占满共享窗口且全部排在慢 parser 未完成 chunk 之后时，慢 parser 拿不到 credit
  补缺口，窗口内帧永远无法提交。是承重墙。
- **`errorCodeToString`**：初筛误判为纯测试消费方，实际 `tools/ref_archive` 的
  错误输出在用；保留函数与测试。（教训：消费方检索必须覆盖 `tools/`，
  `src/+include/+tests/` 不够。）
- **`findFirstRecordStart` 边界对齐状态机**：三篇 bug-fix 笔记垒出的正确性，
  重写风险远大于可读性收益。

## Alternatives considered

- **保留 move 语义作为"完整类型契约"**：streambuf 族本来就不可移动
  （`std::streambuf` 自身禁拷贝），`CompressedInputStream` 也已禁用 move；
  为一个处处不可用的操作维护正确性，是把 postmortem 的修复成本永久化。
- **只删小件、不动 gzip move**：净删只剩约 40 行，最大单项（约 150 行）继续
  由测试自证存在；审计意义大打折扣。
- **把 `GzipStreamBuf` 整体降为非公开**（移进 `.cpp`）：需要把解压行为测试
  改道 `CompressedInputStream` 间接覆盖，测试重写成本高于收益；类保持 public
  但注释更新为真实理由。
- **扩展名探测保留作"用户友好"**：1 字节输入在两种分类下都是错误退出，
  差别仅是错误文案；为病态输入的文案维护 60 行不合理。

## Consequences

- 净删 175 行；`GzipStreamBuf` 的 move bug 类在编译期不可能复现（postmortem
  文档保留，历史记录不改写）。
- 行为变化（均属病态输入的报错分类，正常路径零影响）：恰好 1 字节的压缩格式
  输入文件现在按未压缩处理、报 FASTQ 格式错误而非 gzip 错误；`ratio_probe`
  对这类输入的 compression 标签输出 `none`。
- `CompressionFormat` 枚举全值在 `compressionFormatName` 的 switch 中显式覆盖，
  新增枚举值漏分支会被编译器提示（`-Wswitch` 在 `-Wall` 内）。
- 公开头文件表面收窄：`compressed_stream.h` 少一个函数、一个枚举值、两个 move
  声明；`fastq_parser.h` 少两个访问器；`types.h` 少一个方法。项目本就无 API/ABI
  兼容承诺，无迁移成本。
- max 系列默认值恢复单一事实源，后续调 `kMaxDefault*` 不会再漏改 CLI 默认。

## Verification

- `./scripts/build.sh clang-debug` 通过，无新警告；`./scripts/test.sh clang-debug`
  22/22 通过（含 frozen fixture 字节稳定门禁与 e2e CLI smoke）。
- 56 MiB 真实语料（`corpus/SRR2962693_1.head200k.fastq`）压缩→解压 round-trip
  `cmp` 逐字节一致；压缩输出 13,552,384 B（约 4.18×）。
- `./scripts/lint.sh format-check` 通过。
- 残留扫描：`rg` 确认 `detectCompressionFormatFromExtension`/`kUnknown`/
  `recordNumber`/`ReadRecord::length`/`kMaxCompressDefault` 在 src/include/tests/tools
  零引用；`docs/reviews/` 内命中为时点快照，按惯例不改写。
