# Agent Note: BoundedLineReader 前向缓冲扫描模式（kBuffered）

Status: implemented

## Problem

在 libc++ 中，`std::istream::getline(char*, n)` 的实现是逐字节循环调用
`rdbuf()->sgetc()` 与 `rdbuf()->sbumpc()`，随后 `BoundedLineReader::readLine`
还要把整行再 `append` 一次。实测 128 MiB Illumina FASTQ（约 144 万行）上，
单线程 `getline` 行扫描仅约 161–181 MiB/s，成为顺序压缩路径（gzip / stdin /
双端 / `--parse-workers 0`）的首要瓶颈（`reader work` 占流水线 wall 约 67%），
也在并行解析中拉高 CPU 占用。

直接把所有 `BoundedLineReader` 调用点无条件改成内部预读会破坏两个既有契约：

- `findFirstRecordStart` 会在行扫描中途调用 `input.seekg(...)`，内部预读缓冲
  会使流位置与逻辑位置脱节；
- `--profile auto` 采样结束后，顺序路径会把同一个 `*primaryStream` 交给
  `CompressPipeline` 构造新的 `FastqParser`，预读缓冲会丢失尚未消费的前瞻字节；
  单元测试也有若干用例在 `FastqParser` 之后检查 `input.peek()`。

## Decision

在 `include/fqc/io/bounded_line_reader.h` 引入 `LineBufferMode`：

- `kUnbuffered`（默认）：沿用 `stream_.getline` 分块扫描，底层流位置严格停在
  已消费物理行之后，供 `findFirstRecordStart`、profile 采样与需要检查流位置的
  调用方使用。
- `kBuffered`：复用 `BoundedLineReader` 已有的 64 KiB `chunk_` 成员（零额外内存
  分配），通过 `stream_.read(...)` 批量填满缓冲并用 `std::memchr` 扫描 `\n`，
  直接从缓冲切片 `append` 到目标 `std::string`。

关键不变量：

- `refillBuffered()` 先查 `stream_.bad()` 再查 `stream_.eof()`，确保部分读触发
  `badbit` 后在前缀耗尽时必报 `kStreamError`，不会折叠成干净 EOF。
- `rawBytes` 严格按从缓冲消费的逻辑字节计账（含 `\r`、`\n` 与超长行排空字节），
  因此 `FastqParser::bytesConsumed()` 即使在底层 `stream_` 预读到 EOF 时也保持
  逐字节精确。
- `ParallelParsePipeline` 的解析循环不再以 `while (file && ...)` 作为条件，改由
  `if (file)` 守卫打开/定位后用 `while (recordStart < chunkEnd && !stopToken.stop_requested())`：
  否则 `kBuffered` 预读触及 EOF（置 `eofbit|failbit`）时会把尚留在 64 KiB 缓冲内
  的尾部记录提前截断。

三条前向独占流的生产解析路径显式启用 `LineBufferMode::kBuffered`：
`CompressPipeline`、`ParallelParsePipeline` 与 `MaxRatioEngine`。
与前续笔记 [FASTQ 行读取改为固定缓冲分块扫描](../bug-fix/2026-11-08-bounded-fastq-line-read.md)
互补：既有有界上限与错误语义不变，只在独占前向路径切换到批量预读。

## Alternatives considered

- **在 `FastqParser` 内部另写一套缓冲读取器**：会让 CRLF 规范化、超长行排空与
  `bytesConsumed` 记账再次分裂成两份状态机；放进 `BoundedLineReader` 并复用同一
  64 KiB `chunk_` 只增加约 90 行实现，且两种模式共享同一返回契约。
- **直接全局切换为 `kBuffered` 并给 `findFirstRecordStart` 加 `resetBuffer()`**：
  无法解决 `--profile auto` 采样后把不可 seek 的 gzip/stdin 流交接给
  `CompressPipeline` 的问题（除非把 `FastqParser` 所有权整体塞进 `CompressPipeline`
  接口，扩大 API 耦合）。显式双模式让“流交接安全”和“前向吞吐”各得其所。
- **把 `std::ifstream` 换成 POSIX `read()` / `mmap`**：破坏 `std::istream` 抽象，
  无法透明覆盖 `GzipStreamBuf` 与 `PrependInputStream`（stdin），违背轻量化与
  统一 I/O 边界原则。

## Consequences

- 收益：顺序压缩（含 gzip/stdin/双端）与并行解析的前向扫描吞吐大幅提升；128 MiB
  realistic 同窗口 A/B 中（`--profile auto`，归档逐字节一致），顺序路径 +40.1%
  （207.5 → 290.7 MiB/s），并行 K=4 +15.0%（335.6 → 385.9 MiB/s）。
- 收益：复用 `BoundedLineReader` 已有的 64 KiB 成员缓冲，不增加单对象常驻内存，
  不改变归档字节或帧边界。
- 代价：`BoundedLineReader` 多维护 `mode_` / `bufPos_` / `bufEnd_` 与约 90 行缓冲
  路径代码；调用方启用 `kBuffered` 时必须遵守“不再直接读取/seek 底层 `std::istream`”
  的前向独占契约。

## Verification

- 新增 5 项单测（`tests/io/fastq_parser_test.cpp`）：混合 CRLF/空行/无尾随换行与
  `kUnbuffered` 逐字段及 `bytesConsumed` 一致、精确跨 64 KiB 边界的 `\r|\n` 规范化、
  跨块超长行精确排空、`underflow` 首块内抛错立即 `kIOError`、以及满 64 KiB 块后抛错
  报 `kIOError`。
- 差分 fuzz（`tests/fuzz/fastq_parser_fuzz.cpp`）：后缀解析切换为 `kBuffered`，与前段
  `kUnbuffered` 自动交叉差分，11 秒 608,760 次执行无崩溃或不一致。
- `clang-debug` / `clang-tsan` / `clang-asan` / `clang-release`：22/22 全部通过。
  静态检查门禁以 CI 锚定的 clang-tidy-18 为准；本机 clang-tidy-19 对
  `src/io/bounded_line_reader.cpp` 无告警，但其全文件扫描其他生产文件会命中
  与本次改动无关的既有版本差异告警，因此不把“19 全量零告警”作为验收口径。
- 同窗口 A/B（128 MiB realistic × 5，`--profile auto`，`byte_eq=True`）：
  `seq0` 207.5 [195.2..213.0] → 290.7 [276.6..293.4] MiB/s（+40.1%）；
  `par4` 335.6 [332.3..359.1] → 385.9 [348.1..395.2] MiB/s（+15.0%）。
