# Agent Note: 并行边界对齐差分 fuzz

Status: implemented

## Problem

`findFirstRecordStart` 是全仓最容易出边角 bug 的状态机：它同时处理行首对齐、
7 行窗口、`@` 质量行假警报、残段形状和 EOF 尾部，历史上已有多轮独立修复。
现有 `tests/fuzz/fastq_parser_fuzz.cpp` 只覆盖顺序 `FastqParser`，并行对齐仅靠
手写单元测试，缺少对随机输入/随机切分点的性质检查。

## Decision

在现有 `fastq_parser_fuzz` 内增加同一输入的差分检查，不新增第三个 fuzz target，
从而自动复用现有 CI 与 nightly 入口：

1. 先用 `FastqParser` 顺序解析，并逐条喂给 `encodeFrame`；只有 parser 与 encode
   都成功的输入才视为“生产有效”，收集这些记录的起始偏移。偏移通过跳过
   `\n` / `\r\n` 空行独立计算，同时与 parser 报告的 `lastRecordStartBytes()`
   交叉断言，防止空行偏移口径漂移。
2. 用输入首尾字节与长度哈希出一个切分点，构造从该点开始的流并调用
   `findFirstRecordStart`。
3. 当顺序解析且 encode 全部成功时通过独立于 `NDEBUG` 的 `fuzzCheck`（失败即 `std::abort()`）断言：
   - 对齐结果是首个 `>= split` 的记录起点；若不存在则是 `nullopt`；
   - 从该起点重新解析到 EOF，得到的记录序列等于顺序结果的对应后缀。
4. 顺序解析或 encode 失败的输入仍执行对齐调用，用于覆盖错误路径的崩溃/UB，但不
   比较错误文案：对齐层把内容校验留给 encodeFrame，且对 EOF 尾部有文档化的保守
   歧义，错误信息不属于稳定契约。

## Alternatives considered

- **新建 `alignment_fuzz` target**：隔离更清晰，但需同步改 CMake、CI、nightly
  与测试文档，收益只是拆文件；现有 harness 已经按同一输入驱动 parser，扩展更便宜。
- **对所有切分点做穷举差分**：覆盖更全，但每轮输入要 O(n²) 解析，libFuzzer 吞吐
  不可接受；单点哈希随机化在多轮 fuzz 中足以扫到不同边界。
- **无效输入也要求错误码完全一致**：会把文档明确保留的“短 EOF 尾部保守跳过”
  变成不稳定断言；且 sequence 以 `@` 开头这类 parser 可读、encode 拒绝的输入，
  两条路径的报错阶段本来就不同。
- **只检查对齐返回非空**：无法发现跳过一条合法记录或返回错误偏移；后缀逐记录
  比较才能真正验证“记录顺序与内容一致”。

## Consequences

- 每次 fuzz 输入多一次对齐扫描与最多一次后缀解析；本地 15 秒参数短跑为 16 秒
  672,771 次执行，仍在 CI 预算内。
- 有效输入的任何对齐偏移/后缀记录序列漂移会触发断言；无效输入仍主要依赖 ASan/UBSan
  捕获越界与 UB。该 harness 不模拟 worker 的 chunk 发射所有权，记录间空行跨
  chunk 导致的重复发射由[并行 chunk 所有权修复](../bug-fix/2026-12-28-parallel-blank-line-chunk-ownership.md)
  的集成回归覆盖。
- 不改变生产代码与既有单测；CI 命令无需调整。

## Verification

- `clang-fuzz` 构建通过；`fastq_parser_fuzz` 使用 `tests/fixtures/sequential-v2/input_*.fastq`
  种子运行 10 秒参数（实际 11 秒），636,280 runs，无断言/崩溃。
- 既有 `parallel_parse_pipeline_test` 与 `fastq_parser_test` 继续通过。
