# Agent Note: FASTQ 单行上限与内存预算联动

Status: implemented

## Problem

`FastqParser` 的单行上限长期是固定 64 MiB，与 `--memory-limit` 无关。低内存档下
单条记录的四行、字符串增长时的容量翻倍，以及并行解析的 K 个 reader 会叠加，
64 MiB 预算仍可能因一条超大行先分配数十 MiB；profile 采样、顺序/并行 pipeline
和 max-ratio engine 各自构造 parser，更让默认上限无法自然下沉。

之前的聚合预算笔记已把这项列为剩余边界：帧内峰值有预算，但 parser 在记录进入
帧之前就能分配整行。

## Decision

`include/fqc/commands/archive_engine.h` 提供单一推导：

```text
maxFastqLineBytes = min(64 MiB,
    (memoryLimit - 16 MiB codec reserve) / (16 * activeReaders))
```

系数 16 来自单条记录最多四行、每行 `std::string` 增长最多约 2 倍容量，再留一倍
余量给采样与帧工作；`activeReaders` 取同时活跃的 parser 数：双端模式为 2（primary +
mate 锁步），普通未压缩单端文件并行时为 K，非普通未压缩文件、stdin 与
`--parse-workers 0` 为 1。默认 16 GiB 下仍被 64 MiB 封顶，默认行为与归档字节不变；
64 MiB 下双端上限为 1.5 MiB，K=4 时上限为 768 KiB。

同一个 `maxLineBytes` 贯穿：

- 主线程 profile 采样的 primary/mate `FastqParser`；
- `CompressPipeline` 与 `ParallelParsePipeline` 构造器，并传给每个 worker parser
  与 `findFirstRecordStart`；
- max-ratio engine 的单 reader parser。

## Alternatives considered

- **只给命令层采样 parser 降上限**：pipeline worker 会重新用默认 64 MiB 构造，
  仍能绕过预算；必须把上限作为 pipeline 构造契约显式传入。
- **把全部非预留预算都给一行**：单条记录可占满预算，随后帧累积和采样没有空间，
  无法兑现聚合内存承诺。
- **在 parser 内部按记录精确计费并拒绝**：更准确，但需要把帧预算/采样预算概念
  引入 IO 层，并把“先分配再拒绝”改成更复杂的预扫描，复杂度和收益不成比例。
- **保留固定 64 MiB**：低内存档仍可被单行打满，等于放弃已经建立的硬上限叙事。

## Consequences

- 低内存档会拒绝超过推导上限的单行，这是有意收紧；默认高预算档不变。
- 上限按“可能并行 reader 数”保守计算；小文件或 gzip 实际走单 reader 时仍可能
  用 K 的系数，换来构造 parser 前无需先读样本即可确定一致上限。
- 这不是 allocator 级硬上限：单条记录仍在 parser 内构造，但分配规模已有与预算
  挂钩的显式上界。
- 顺序解析、并行对齐、采样与 max-ratio 不再各自持有不同的行长默认值。

## Verification

- `ArchiveEngineTest.DerivesFastqLineCapFromMemoryAndReaderFanout` 固定公式边界。
- `ArchiveEngineTest.RejectsLineAboveMemoryDerivedCapDuringAutoSampling` 验证 64 MiB /
  K=4 下超限行在 `--profile auto` 采样阶段以 `kFormatError` 失败且不产生输出；
  `ArchiveEngineTest.RejectsLineAboveMemoryDerivedCapInParallelWorker` 覆盖显式 profile
  跳过采样后的并行 worker 拒绝路径。
- `ArchiveEngineTest.RejectsPairedLineAboveTwoReaderMemoryCap` 验证 64 MiB 双端模式按
  2 个活跃 reader 收紧到 1.5 MiB（低于单 reader 3 MiB），mate 超限行直接失败且不产生输出。
- `clang-debug` / `clang-asan` / `clang-tsan` / `clang-release`：22/22 通过；`clang-fuzz` 构建通过。
