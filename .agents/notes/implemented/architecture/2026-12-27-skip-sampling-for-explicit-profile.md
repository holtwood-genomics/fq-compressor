# Agent Note: 显式指定 profile 时跳过主线程采样

Status: implemented

## Problem

`ArchiveEngine::compress` 此前无论用户传 `--profile auto` 还是显式 `--profile`
（如 `illumina` / `ont`），都在主线程串行读入最多 50,000 条记录或 512 MiB 的
`sample`，最后才在 `request.profile.has_value()` 分支直接忽略 `detectProfile(sample)`。

这在显式 `--profile` 场景下带来三处纯粹浪费：

- 启动并行流水线前，主线程白白串行解析了一大段输入（128 MiB Illumina 约 65 ms /
  17%；128 MiB ONT 约 360 ms / 68%）；
- 对 ≤ 512 MiB 的长读（ONT / PacBio）文件，整份文件被主线程采样一次吞完，
  `inputFileSize > sampleEndOffset` 恒为假，导致阶段 H 的并行解析根本无法启动
  （`parser=1`）；
- `sample` 在流水线启动初期占用的常驻内存（默认 16 GiB 档下 ONT 最高可达 512 MiB）
  与逐帧预算扣减对显式 profile 毫无必要。

## Decision

在 `src/commands/archive_engine.cpp` 中把 `--profile auto` 采样抽为局部 helper
`sampleForAutoProfile`，仅在 `!request.profile.has_value()` 时执行：

- 显式指定 `request.profile` 时跳过采样，`sample` 保持空、`sampleHeldBytes = 0`、
  `sampleEndOffset = 0`；
- 普通未压缩文件走并行解析时，主线程甚至不再打开无用的 `primaryStream`，直接从字节
  0 切分给 K 个 parser worker；非并行路径（gzip / stdin / 双端 / 空文件 /
  `--parse-workers 0`）仍在创建 `OutputTransaction` 前打开输入流，保持缺失输入
  fail-closed 不触碰输出目录的既有行为；
- `--profile auto` 采样后若进入并行解析，立即 `primaryStream.reset()` 释放采样阶段
  持有的文件句柄；
- `ArchiveEngine::compress` 认知复杂度同步降至 `clang-tidy` 60 阈值以下。

`--profile auto` 的采样上限、检测规则与 move 所有权契约保持不变，详见
[Profile 采样按值移交并移动消费](../simplification/2026-12-26-profile-sample-move-ownership.md)
与 [聚合内存预算与采样边界](../bug-fix/2026-11-06-aggregate-memory-budget.md)。

## Alternatives considered

- **缩小 `--profile auto` 的 512 MiB / 50,000 条采样上限**：能连带加速 `auto` 模式，
  但会改变已文档化的 `auto` 判定窗口（`ARCHITECTURE.md`），且并不能消除显式
  `--profile` 场景下仍执行无用采样的逻辑缺陷；两者正交，本轮只解决显式 profile 的
  无用采样。
- **保留采样仅用于前置校验首块格式**：会继续阻塞并行解析与长读启动，而流水线自身
  已有完整的 fail-closed 错误传播和 `OutputTransaction` 临时文件回滚，无需靠主线程
  预读兜底。

## Consequences

- 收益：显式 `--profile` 下不再有主线程预解析延迟和采样常驻内存；≤ 512 MiB 长读文件
  首次真正启用 K 路并行解析，256 MiB realistic ONT 压缩吞吐从 328.2 跃升至
  853.3 MiB/s（+160% / 2.60×），压缩比逐位一致。
- 收益：顺序路径（`--parse-workers 0`）与 `K=1` 均从字节 0 以空 sample 启动，
  `K=0/1` 归档逐字节一致门禁在显式与 `auto` 两种模式下继续双双成立。
- 行为边界（有意变化）：显式 `--profile` + 并行 `K > 1` 时，块切分起点由
  `[sampleEndOffset, fileSize)` 变为 `[0, fileSize)`，因此与旧版相比仅帧切分点不同
  （记录内容、顺序、压缩比与 round-trip 解压完全一致）；顺序路径与 `--profile auto`
  归档逐字节不变。
- 代价：低内存下显式 `--profile` 因 `sampleHeldBytes = 0` 会得到略大的 `maxFrameBytes`，
  这更贴合真实常驻内存，没有破坏硬上限。

## Verification

- 更新 `ArchiveEngineTest.SampleBoundaryPreservesAllRecordsAt64MiB` 使用 `std::nullopt`
  （`auto`）确保继续真实覆盖采样边界；`SequentialAndSingleParserFrameIdenticallyAt64MiB`
  同时验证显式与 `auto` 两种模式的 `K=0/1` 逐字节一致。
- 新增 `ArchiveEngineTest.ExplicitProfileSkipsSamplingAndCompressesLongReads`：未标注
  长读在 `auto` 下报错，在显式 `--profile ont` + `parseWorkers=4` 下正常压缩并逐字节
  round-trip。
- `clang-debug` / `clang-tsan` / `clang-asan` / `clang-release`：22/22 全部通过。
  静态检查门禁以 CI 锚定的 clang-tidy-18 为准；本机 clang-tidy-19 对
  `archive_engine.cpp` 的全文件扫描会命中既有共享头/旧代码的版本差异告警，
  因此不把“19 零告警”作为验收口径。
- 同窗口 A/B（`tests/e2e/test_performance.sh`，256 MiB realistic × 5，显式 profile，
  含本优化与 `kBuffered` 组合）：
  - `illumina_256mib`：364.20 [353.94..386.61] → 440.87 [433.27..474.15] MiB/s（+21.1%），压缩比 3.3313× 一致；
  - `ont_256mib`：328.20 [304.76..341.33] → 853.33 [800.00..984.61] MiB/s（+160.0% / 2.60×），压缩比 2.6257× 一致。
- 独立归因 A/B（128 MiB Illumina × 5）：`explicit par4` 从 344.4 → 456.4 MiB/s（+32.5%，
  对比纯 `kBuffered` 的 `auto par4` +15.0%）。
