# Agent Note: Profile 采样按值移交并移动消费

Status: implemented

## Problem

`ArchiveEngine` 的 profile sample 以 `std::span<const ReadRecord>` 传给两条压缩流水线。
span 不拥有内存，因此顺序 reader 与并行 worker 0 都必须把最多 50,000 条采样记录逐条深拷贝
进帧累积器；调用侧的 sample 又活到整个 `run` 结束。低内存预算下采样上限是
`(memoryLimit - 16 MiB) / 8`，64 MiB 预算可接近 6 MiB，payload 会在启动阶段真实翻倍。

内存预算决策仍见
[聚合内存预算与采样边界](../bug-fix/2026-11-06-aggregate-memory-budget.md)。
那篇笔记建立的“未 drain 采样可能与帧同峰，先扣预算”约束仍然成立；本笔记只移除额外复制，
不改变预算分摊。

## Decision

`CompressPipeline::run` 与 `ParallelParsePipeline::run` 按值接收
`std::vector<ReadRecord> initialRecords`；`ArchiveEngine` 用 `std::move(sample)` 移交。
顺序 reader / 并行 worker 0 播放采样时逐条 `std::move` 进 `FrameAccumulator`，播放结束后
用空 vector 交换释放记录槽外壳。错误/取消路径也在同一位置释放未消费记录，所有权始终只有
pipeline 内这一份。

帧内容、分帧 retained-byte 规则、采样终点和内存预算公式不变，因此归档字节不变。调用方仍可
显式复制 vector 后传入（测试为了方便这样做），但生产路径不再发生隐式全量深拷贝。

## Verification

- `CompressPipelineTest.InitialRecordsEmittedFirst`、
  `ParallelParsePipelineTest.SampledSingleWorkerIsByteIdenticalToSequential` 与
  `ArchiveEngineTest` 全部通过；并行/顺序采样归档逐字节一致门禁保持。
- 同窗口 A/B（A=移动语义，B=移动前但已包含 capacity 修复；release、
  `--memory-limit 64`、64 MiB realistic ×5）：
  - illumina compress maxRSS 24,172 vs 26,700 KiB（降 9.5%）；
  - ONT compress maxRSS 20,752 vs 26,420 KiB（降 21.5%）；
  - 压缩比完全相同，round-trip `cmp` 通过；吞吐中位数无回退（差异在 spread/时钟噪声内）。

## Alternatives considered

- **保留 span + 内部复制**：API 最轻，但所有权事实说谎——调用侧与流水线同时持有两份
  payload，低内存下正是预算模型最想消除的峰值。
- **`shared_ptr` 或带释放回调的 span**：能共享所有权，但把生命周期从词法所有权变成跨线程
  引用计数/回调，违背管线当前的简单 ownership 风格。
- **在主线程先把采样灌成首帧再启动流水线**：能避免 pipeline API 变更，却把命令层的采样逻辑
  与两种流水线的分帧细节重新耦合；并行/顺序帧边界一致性也更难守。

## Consequences

- 收益：生产路径少一次最多 50,000 条记录的字符串深拷贝；64 MiB realistic A/B 中压缩
  maxRSS 降约 2.5–5.7 MiB，ONT 长读尤其明显。
- 收益：sample 的物理生命周期与 ownership 一致，后续讨论内存预算时不再需要把“调用侧样本
  + pipeline 复制件”当成两份额外状态。
- 代价：pipeline public API 从 span 改为按值 vector；外部调用者若继续使用 lvalue，会显式/隐式
  复制一份。该项目没有稳定库 ABI 承诺，生产调用点已改为 move。
- 边界：`sampleBytes` 仍按原样从逐帧预算中扣除。这不是漏改：采样在 drain 前可与已关闭帧
  同峰，保守扣减仍然成立；移动语义只消除第二份复制，不消除采样本身。
