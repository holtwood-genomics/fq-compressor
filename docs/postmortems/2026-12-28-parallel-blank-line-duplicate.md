# 并行解析空行跨界导致记录重复压缩

- 日期：2026-12-28
- 严重度：critical
- 状态：closed
- 引入点：a50c0ce（阶段 H 并行解析首版）
- 相关：`src/pipeline/parallel_parse_pipeline.cpp`、`include/fqc/io/fastq_parser.h`、`src/io/fastq_parser.cpp`、`docs/postmortems/2026-08-04-parallel-alignment-silent-skip.md`

## 症状

合法 FASTQ 中若两条记录之间有空行，且并行 chunk 边界落在空行段内，压缩成功并产出归档自洽的 `.fqc`：`verify` 返回 0，但解压结果比输入的记录序列多出重复记录。结果随 `--parse-workers` 改变；同一输入在顺序路径下正确。

## 复现

构造 33 B 最小输入：

```bash
printf '@r0\nACGT\n+\nIIII\n\n@r1\nTGCA\n+\nJJJJ\n' > blank.fastq
fqc compress -i blank.fastq -o blank.fqc --profile illumina --parse-workers 2 -f
fqc verify -i blank.fqc   # 通过
fqc decompress -i blank.fqc -o blank.out.fastq -f
```

修复前 `blank.out.fastq` 为 48 B，`@r1` 出现两次；顺序路径输出的是去掉空行后的
32 B canonical FASTQ，`@r1` 只出现一次。该几何是确定性的：K=2 时 `chunkEnd=17`，
空行占偏移 16，`@r1` header 从偏移 17 开始。

## 调查

1. 审核显式 profile 跳过采样时，先用含随机记录间空行的有效 FASTQ 做压缩-解压
   property 对照：80 例中 4 例不一致，失败样本全部表现为重复记录而非字节噪声。
2. 对最小输入枚举 worker 数：K=0/1 正确，K=2 重复，K=4 因边界恰好不同而正确，
   排除编码器或 zstd 层问题，定位到并行切块所有权。
3. 对照 `FastqParser` 与 worker 循环：parser 会跳过记录前空行，但 worker 用上一条
   记录结束后的 `bytesConsumed()` 代理“下一条记录起点”。该代理在有空行时早于真实
   header。
4. 用 8 MiB、`--profile auto`、周期性空行输入对照 master：master 也重复
   `@read19548`（输入 22,164 条、输出 22,165 条），证明根因是并行解析首版以来
   潜伏的 ownership bug；显式 profile 跳过采样只是让小文件也更容易进入该路径。

## 根因

worker 的所有权判据与 FASTQ 的真实记录起点不一致。正确规则是“header 的第一个
字节落在哪个 chunk，记录就归哪个 worker”；实现却用“上一记录结束位置是否仍小于
`chunkEnd`”推断下一条记录归属。空行使这两个位置分离：上一 worker 会解析并发射
真实 header 已落入下一 chunk 的记录，而下一 worker 的边界对齐也会找到同一 header
并再次发射。归档内部 checksum 只能证明“写进去的字节流自洽”，不能证明它与源
FASTQ 的记录序列一致，因此损坏静默通过 `verify`。

## 修复

`FastqParser` 在跳过空物理行时记录第一个非空 header 行的逻辑字节偏移，并在成功
返回记录后通过 `lastRecordStartBytes()` 暴露；`ParallelParsePipeline` 仍用上一记录
结束位置作为“是否继续探测”的游标，但每次成功解析后用
`parseBase + lastRecordStartBytes()` 重新判定所有权。若真实 header 已经
`>= chunkEnd`，当前 worker 不发射该记录并停止，由下一 worker 独立流重新读取并发射。

该修复针对根因：所有权现在直接绑定到记录的身份起点，而不是依赖“上一记录结束
位置等于下一记录起点”这一只在无空行时成立的隐含不变量。私有 worker 流最坏多解析
一条越界记录，没有共享状态或字节丢失。

## 验证

- 新增 `ArchiveEngineTest.ParallelParseDoesNotDuplicateRecordAcrossBlankLineBoundary`：
  修复前最小输入压缩为 3 条记录且 `@r1` 重复；修复后为 2 条，canonical round-trip
  完全一致。
- 新增 `FastqParserTest.TracksLastRecordStartAfterSkippedBlankLines`，直接固定跳过
  连续空行后的 header 偏移。
- 8 MiB、`--profile auto`、周期性空行复核：修复后输出 22,164 条，无重复。
- 80 个含随机记录间空行的小型有效 FASTQ（K=2/3/4/8）压缩-解压对照：0 个内容差异；
  空行数 1/2/8/64 × K=2..8 的 28 个定向边界组合也无重复/丢失。
- `clang-debug` / `clang-release` / `clang-asan` / `clang-tsan`：22/22 全部通过；
  `fastq_parser_fuzz` 11 秒 636,280 次执行、`archive_reader_fuzz` 6 秒 292,331 次
  执行无崩溃或断言失败。

## 后续与教训

- 所有权边界必须按**实体起点**判定，不能按前一实体结束位置或扫描游标推断；凡
  语法允许分隔符/空行/注释存在，二者就不是同一位置。
- 并行切块测试语料必须显式包含跨越 chunk 边界的空行；只测连续 FASTQ 记录无法覆盖
  这类 ownership bug。
- `verify` 不是源文件保真证明：它验证归档内部完整性，不知道压缩前源输入。涉及
  压缩正确性的测试必须以解压后的记录序列对照 canonical 源。
- 这与 2026-08-04 的静默跳过复盘同族但方向相反：那次是无人拥有畸形记录，这次是
  两个 worker 同时拥有同一条合法记录。共同教训是 chunk ownership 必须有单一、
  可测试的逻辑定义。
