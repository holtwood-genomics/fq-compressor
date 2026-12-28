# Agent Note: 并行解析按真实记录起点判定 chunk 所有权

Status: implemented

## Problem

`FastqParser` 接受并跳过记录前的空物理行；但 `ParallelParsePipeline` 发射记录时
原本只用「上一条记录结束后的 `bytesConsumed()`」作为下一条记录是否仍属于当前
chunk 的代理位置。若 chunk 边界落在两条记录之间的空行段：

1. 上一 worker 看到代理位置仍小于 `chunkEnd`，继续读取并发射下一条记录；
2. 该记录的真实 header 其实已经落在下一 chunk；
3. 下一 worker 的 `findFirstRecordStart` 也会正确对齐到同一个 header 并再次发射。

结果是同一条记录被压缩两次。归档自身 checksum 与 `verify` 仍通过，因为归档内部
完全自洽——这是静默数据损坏。最小复现是 33 B 输入
`@r0\nACGT\n+\nIIII\n\n@r1\nTGCA\n+\nJJJJ\n`：K=2 时 worker 0 的
`chunkEnd=17`，空行占偏移 16，`@r1` 从偏移 17 开始；修复前压缩结果是 3 条记录，
`@r1` 重复一次。

该所有权缺陷在并行解析引入后已经潜伏存在；[显式 profile 跳过采样](../architecture/2026-12-27-skip-sampling-for-explicit-profile.md)
让小型显式 profile 输入也从字节 0 直接进入并行解析，使触发面显著扩大。检索既有
笔记后确认：[对齐区静默丢弃](2026-10-01-parallel-parse-alignment-silent-drop.md)
与['@' 质量行边界](2026-11-08-parallel-alignment-at-quality-boundary.md)
覆盖的是 `findFirstRecordStart` 的候选分类；[差分 fuzz](../testing/2026-12-26-parallel-alignment-differential-fuzz.md)
覆盖的是对齐偏移与后缀解析等价性。三者都与本篇部分重叠，但都没有覆盖「worker
是否应当发射已解析记录」这一所有权判定，本篇不取代它们。

## Decision

所有权严格按**空行之后的真实 header 起点**判定：

- `FastqParser` 在跳过空物理行时记录第一个非空 header 行的逻辑字节偏移，并在
  成功返回记录后通过 `lastRecordStartBytes()` 暴露；该偏移与 `bytesConsumed()`
  使用同一坐标系，不要求底层流可 seek。
- `ParallelParsePipeline` 仍把上一条记录结束位置当作「是否继续探测下一条记录」
  的位置，但不再把它当作所有权依据。每次 `readRecord()` 成功后，worker 用
  `parseBase + lastRecordStartBytes()` 判定真实起点；若它已经 `>= chunkEnd`，
  立即停止且不发射该记录，交由下一 worker 发射。
- 因每个 worker 使用私有 `ifstream`，这种最坏一条记录的越界预读没有共享状态或
  字节丢失；下一 worker 会独立重读同一字节区间。

无空行输入的行为不变：上一条记录结束位置就是下一条 header 起点，原有循环几何
已经正确。归档格式、帧编码、顺序压缩路径与 paired/gzip/stdin 路径均不变。

## Alternatives considered

- **拒绝 FASTQ 记录间空行**：能绕开所有权歧义，但顺序 parser、对齐状态机与 fuzz
  语料都早已接受空行；为了并行实现细节收紧输入格式会破坏既有行为，也解决不了
  已经存在的合法语料。
- **把空行 eager-consume 到上一条记录末尾**：能让 `bytesConsumed()` 继续充当
  所有权位置，但会改变采样终点、EOF 记账与 parser 的逐行读取边界；当空行后没有
  下一条记录时也会提前触碰底层 EOF/错误，语义波及面更大。
- **用 `canonicalFastqBytes(record)` 反推真实起点**：canonical 长度不包括被跳过的
  空行，也不表达 CRLF 规范化前的物理字节，不能作为文件偏移依据。
- **读到越界记录后 seek/pushback 归还**：普通 `stdin` 与 gzip 流不可 seek，且
  `kBuffered` 已合法预读；在并行私有流上根本没有必要归还，下一 worker 独立打开
  文件即可。
- **只修改 `findFirstRecordStart`**：对齐函数返回的本来就是真实 header 起点，
  bug 不在对齐结果，而在 worker 发射前没有使用同等所有权语义；只改对齐无法修复。

## Consequences

- 收益：记录间空行跨越 chunk 边界时，并行压缩与顺序压缩产出同一记录序列；不再
  生成能通过 `verify` 但含重复记录的损坏归档。该修复同时覆盖 `--profile auto`
  的大文件并行续接与显式 `--profile` 从字节 0 启动的新路径。
- 代价：`FastqParser` 增加 8 字节状态与一个小的只读访问器；worker 在空行跨界的
  情况下最多多解析一条随后被丢弃的记录。无空行输入没有额外分支以外的运行时
  成本，归档字节与帧切分不变。
- 已知边界：若越界记录本身在 parser 结构层已经损坏，当前 worker 会在所有权检查
  前报错；因为顺序路径对同一输入也必然失败，这不构成静默丢弃或数据分歧。

## Verification

- 新增 `ArchiveEngineTest.ParallelParseDoesNotDuplicateRecordAcrossBlankLineBoundary`：
  33 B/K=2 最小复现，修复前 `recordCount=3` 且 `@r1` 重复，修复后压缩记录数与
  canonical round-trip 均正确。
- 新增 `FastqParserTest.TracksLastRecordStartAfterSkippedBlankLines`：直接固定
  跳过连续空行后的 header 逻辑偏移。
- 定向复核 8 MiB、`--profile auto`、周期性空行输入：修复前 master 与本分支均
  输出 22,165 条（输入 22,164 条，重复 `@read19548`），修复后输出 22,164 条且无重复。
- 80 个含随机记录间空行的小型有效 FASTQ（K=2/3/4/8）压缩-解压 property 复核，
  修复后 0 个内容差异；空行数 1/2/8/64 × K=2..8 的 28 个定向边界组合也无重复/丢失。
- `clang-debug` / `clang-release` / `clang-asan` / `clang-tsan`：22/22 全部通过。
- `fastq_parser_fuzz` 11 秒 636,280 次执行、`archive_reader_fuzz` 6 秒 292,331 次
  执行，均无崩溃或断言失败。
