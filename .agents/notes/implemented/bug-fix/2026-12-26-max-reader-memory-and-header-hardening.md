# Agent Note: fqc-max/v1 读取端内存估算与块头加固

Status: implemented

## Problem

`fqc-max/v1` reader 的单块内存估算只累加三路压缩 payload、三路 raw 逻辑流与记录对象，
漏掉了 `decodeLogicalStreams` 把逻辑流复制进 `ReadRecord` 字符串时的第二份载荷；其中
2-bit packed sequence 解码后会约扩大 4 倍。恶意块头可以把 raw/encoded size 声明得仍低于
单块上限，却让实际解码峰值明显超过 `--memory-limit` 的意图。fqzcomp 质量流还会先在
`fqz_decompress` 里产出一份拼接 quality 字节，再重建 v2 逻辑 quality 流，这份临时副本
也没有入账。

块头两处 reserved 字段也没有 fail-closed：checksum 前的 `reserved` 被读出后丢弃，末尾
4 字节从未解析。虽然格式契约明确 header checksum 只覆盖 `header[0..76]`，末尾 reserved
不在 checksum 内，但当前 v1 中它必须为零，非零值意味着损坏或未知扩展。

相关容器边界仍见
[Phase 1 fqc-max/v1 实验容器](../architecture/2026-11-15-max-ratio-phase1-container.md)。

## Decision

把 v2/max 共用的逻辑流解码峰值抽成 `src/format/logical_stream_memory.h`：
压缩输入、解压后的三路逻辑流、记录对象与解码字符串载荷（含 sequence 4× 扩张）都由同一
公式计算。`fqc-max/v1` 在此基础上加上每进程 codec reserve；fqzcomp 块额外计入一份
raw-quality 大小的瞬时副本。估算在读 payload 前完成，超预算直接 `kFormatError`。

块头解析现在读满 88 字节，`reserved != 0` 或末尾 `trailingReserved != 0` 都拒绝。
checksum 覆盖范围保持契约中的 `header[0..76]` 不变；不重排字段、不改变格式版本。

## Alternatives considered

- **在 max_ratio.cpp 复制 v2 的估算公式**：短期最小 diff，但两个格式共用同一份逻辑流
  解码器，估算漂移会重新打开同一个洞；共享公式把事实源放在解码布局旁边。
- **只按 `maxBlockBytes` 的固定除数估算**：实现简单，但压缩率与 recordCount 都由输入
  控制，无法解释 sequence 解码扩张和 fqzcomp 临时副本。
- **把末尾 reserved 纳入 checksum**：更整齐，但 `fqc-max/v1` 契约已经写明 checksum 只覆盖
  `header[0..76]`；改覆盖范围等于改格式语义。当前字段必须为零，显式校验已经能
  fail-closed，未来扩展时再随版本一起重设计。

## Consequences

- 收益：恶意块头不能再借漏算的字符串复制与 sequence 扩张绕过读取端内存意图；fqzcomp
  路径的瞬时副本也被显式入账。
- 收益：v2 与 max 对同一逻辑流布局使用同一估算事实源，后续修正不会只修一边。
- 代价：估算是保守上界，靠近预算边界的少数块可能比旧实现更早被拒绝；这是 hard-limit
  语义下可接受的 fail-closed 方向。
- 边界：该估算仍不是 RSS 证明；allocator 行为、fqzcomp 内部实现细节与压缩侧内存不由此
  覆盖。压缩侧 fqzcomp 的额外工作缓冲需要后续单独记账。
- 验证：`MaxArchiveTest.MemoryBudgetCountsDecodedSequenceExpansion` 与
  `RejectsNonzeroBlockHeaderReservedFields`；既有 v2 `ArchiveTest.FrameBudgetCountsDecodedRecordStringCopies`
  继续通过；`./scripts/test.sh clang-debug` 22/22 通过。
