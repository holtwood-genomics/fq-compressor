# Agent Note: 压缩流入库前回收 compressBound 冗余容量

Status: implemented

## Problem

`compress()` 按 `ZSTD_compressBound(input.size())` 分配输出，压缩成功后只
`resize(result)`；`std::vector::resize(smaller)` 不释放 capacity。高压缩率输入下，
`CompressedFrame` 的三路 payload 会把接近未压缩 raw stream 的 capacity 带进 MPMC 队列、
reorder buffer 与 writer，峰值 RSS 明显高于真实压缩字节数，也让
`compressFrame` “raw ×3 + 一份 compressBound scratch” 的注释模型失真。

直接无条件下沉拷贝又会引入新的瞬时峰值：`compressBound` 旧缓冲与精确尺寸新缓冲同时存在。
若 raw stream 还没释放，逐帧内存峰值可能被放大而不是缩小。

## Decision

`compressFrame` 仍一次只压缩一路；每路压缩成功后先释放对应 raw stream，再调用
`shrinkCompressedStreamForStorage`。只有两个条件同时满足才拷贝到精确尺寸：

- 压缩结果小于刚释放的 raw stream（`exact < raw`，因此拷贝后的 `bound + exact`
  低于该流已经历过的 `raw + bound` 峰值）；
- 冗余 capacity 超过 payload 的 25%（不可压缩或小收益输入不付额外拷贝）。

拷贝发生在 payload 进入 `CompressedFrame`/队列之前。归档字节、zstd 输入参数、帧边界与
`estimateCompressionPeak` 公式都不变；现有预算仍是保守上界，因为拷贝峰值不超过同一路
压缩阶段已经出现的 `raw + compressBound` 峰值。

## Verification

- `ArchiveTest.CompressFrameReclaimsCompressBoundSlack`：高度可压缩帧的三路
  `capacity() == size()`；`CompressFrameSkipsExactCopyWhenCompressionSavingsAreSmall`
  固定低收益输入不付精确尺寸拷贝。
- 同窗口 A/B（A=修复后，B=修复前；release、`--memory-limit 64`、realistic 数据）：
  - 64 MiB ×5：illumina compress maxRSS 26,204 vs 28,836 KiB（降 9.1%），ONT 25,672 vs
    26,972 KiB（降 4.8%）；illumina 压缩中位数相同，ONT 差异在厘秒级时钟分辨率与重叠
    spread 噪声内。
  - 256 MiB ×3：illumina compress maxRSS 26,788 vs 28,712 KiB（降 6.7%），ONT 25,492 vs
    26,976 KiB（降 5.5%）；illumina 压缩中位数相同（243.98 MiB/s），ONT 为 426.66 vs
    441.37 MiB/s，spread 重叠（[393.84..441.37] vs [433.89..457.14]），未构成可判定的
    确定性回退。
  - 两次 A/B 的压缩比完全相同，round-trip `cmp` 由 benchmark 脚本通过。

## Alternatives considered

- **`shrink_to_fit()`**：标准只把它作为非绑定请求，不能作为内存模型依据；显式拷贝到
  精确尺寸至少有明确语义。
- **无条件拷贝到精确尺寸**：实现最简单，但不可压缩输入会多复制接近 raw 大小的字节，
  且若 raw 未释放会抬高瞬时峰值；按收益阈值并先释放 raw 更稳。
- **保持 capacity 不收缩**：零拷贝成本，但队列/保序阶段的 RSS 与真实压缩 payload 脱节；
  对本项目“内存预算可解释”的目标不利。
- **改 zstd 流式压缩逐步增长输出**：避免 compressBound 大缓冲，但把单次 CPU 密集调用变成
  多趟小块调用和更多分支，复杂度/吞吐风险高于一次选择性拷贝。

## Consequences

- 收益：高压缩率帧不再把 compressBound slack 带到 writer/reorder 生命周期；64–256 MiB
  realistic A/B 中压缩 maxRSS 稳定下降约 5–9%。
- 代价：高压缩率 payload 多一次精确尺寸拷贝；256 MiB 上 illumina 中位吞吐无变化，ONT
  可能有约 3% 成本但 spread 重叠，需要更大语料才能判定。阈值刻意跳过低收益输入。
- 边界：这降低实际 RSS，不改变 `estimateCompressionPeak` 的保守预算，也不会自动允许更大
  帧；如要利用空出的预算，需要另行重审逐帧内存模型。
- 边界：allocator 可以保留释放内存，maxRSS 不是即时归还 OS 的证明；这里保证的是对象生命周期
  与 C++ 层面的 capacity 所有权。
