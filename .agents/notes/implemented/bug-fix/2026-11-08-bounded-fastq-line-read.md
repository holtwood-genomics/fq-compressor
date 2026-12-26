# Agent Note: FASTQ 行读取改为固定缓冲分块扫描

Status: implemented

## Problem

`FastqParser::readLine` 原先用 `std::getline(std::string&)` 读完整行后才检查
`maxLineBytes_`。gzip 解压出的恶意超长行会先按整行长度分配内存，绕过
`--memory-limit` 把进程打满。

第一版固定缓冲修复留下三个缺口：

- 每次 `readLine` 都把 64 KiB 栈数组值初始化，短读场 illumina 数据每行都支付一次
  大块清零，解析热路径被无谓放大；
- 并行解析的 `findFirstRecordStart` 仍用无界 `std::getline(std::string&)` 做边界
  对齐，超长行先完整分配后才检查上限，且底层 `bad()` 与干净 EOF 都折叠成
  “没有记录起点”；
- 超长行错误路径无条件 `ignore` 到下一个换行。若当前 chunk 已经消费了本行换行，
  它会额外吃掉下一行，`bytesConsumed` 也不再是精确的字节记账。

## Decision

`include/fqc/io/bounded_line_reader.h` 提供共享 `BoundedLineReader`：每个 reader 持有一份
64 KiB scratch，只在构造时初始化一次，随后按 chunk 扫描物理行；只有累计内容不超过
`maxLineBytes` 才追加到输出字符串。`FastqParser` 与并行边界对齐共用这同一个扫描器，
不再各维护一套行读取语义。

扫描结果显式分为 `kLine` / `kEndOfFile` / `kTooLong` / `kStreamError`，并返回本次消费的
原始字节数（含换行；超长行含被排空的剩余字节）。`FastqParser` 把这些状态映射为既有的
格式错误、I/O 错误与 EOF；`findFirstRecordStart` 也把底层硬错误报成 `kIOError`，不再
误判为空 chunk。

`kTooLong` 只有在当前物理行尚未读完时才 `ignore` 排空；若换行已随当前 chunk 消费或已经
到 EOF，就不再读取下一行。 scanner 自身不做额外 buffering，调用方仍然拥有 stream 位置；
并行对齐在扫描中途 seek 时不需要重置 scanner 状态。

## Verification

- `FastqParserTest.RejectsOversizedLineAcrossChunkBoundary` /
  `AcceptsLongLineBelowLimitAcrossChunkBoundary`：跨 64 KiB 块的拒绝与接受。
- `FastqParserTest.AcceptsFinalRecordWithoutTrailingNewline`：无尾随换行的最后一行不截断。
- `FastqParserTest.OversizedLineAccountingIncludesDrainedBytes` 与
  `OversizedLineDoesNotConsumeNextLineWhenDelimiterAlreadyRead`：超长行错误路径的
  `bytesConsumed` 覆盖被排空字节；无论分隔符是否已随当前 chunk 消费，都不吃下一行。
- `FindFirstRecordStartTest.OversizedLineInAlignmentZoneYieldsError`：并行对齐上限错误。
- `FindFirstRecordStartTest.StreamFailureIsIOErrorNotEof`：底层硬错误不再折叠成 EOF。
- `./scripts/test.sh clang-debug`：22/22 通过。

## Alternatives considered

- **继续用 `getline(std::string&)` + 事后检查**：无法避免先分配整行，恶意输入
  仍可打满内存。
- **改用 `std::istream::get()` 逐字符读**：实现简单，但每次虚函数调用，热路径
  吞吐明显下降；分块 `getline` 保留批量读取。
- **只加大 `maxLineBytes_` 上限**：治标不治本，仍按行分配。
- **保留每次调用一个未初始化栈数组**：能去掉逐行清零，但 64 KiB 栈对象仍随调用
  进出作用域，静态分析也很难证明只读已写前缀；reader 级 scratch 把初始化成本
  固化为每个 parser/对齐扫描一次。
- **在并行对齐里复制一份有界读行逻辑**：改动面最小，但两段状态机很容易再次漂移；
  本次缺口正来自主 parser 与对齐扫描没有共享实现。

## Consequences

- 收益：单行内容内存上界仍由 `maxLineBytes` 控制；普通短行不再支付每行 64 KiB
  清零；并行对齐与顺序 parser 使用同一个 EOF、超限、CRLF 与字节记账语义。
- 收益：并行解析遇到底层 I/O 硬错会 fail loud，而不是把该 chunk 当成空输入，
  避免静默截断。
- 代价：`FastqParser` / `BoundedLineReader` 对象各携带 64 KiB scratch；对象数量
  本来与 reader/worker 数同阶，线程栈可容纳，但这是用固定常驻 scratch 换热路径
  清零成本。
- 边界：本轮尚未与 `--memory-limit` 联动；后续已由
  [单行上限与内存预算联动](2026-12-26-memory-limit-linked-line-cap.md) 收口，
  单行上限按非预留预算与潜在 reader 数推导。
- 边界：scanner 不拥有 stream，也不做并发保护；一个 reader 仍只能属于一个
  reader/worker 线程。
