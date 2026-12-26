# Agent Note: InFlightPermit 所有权与流水线驻留帧预算单源化

Status: implemented

## Problem

`InFlightLimiter` 原接口返回 `bool`，要求源端手工 `acquire`、writer 手工
`release(owner)`。并行解析的 `ReadyFrame` 还专门携带 `chunk` 只为归还 credit；
owner 的 reserved/shared 类型靠 `reservedInUse_` 状态和 FIFO 归还顺序反推，任何
漏还/错序在 Release 下都可能回绕计数并悄悄失去背压。

同时，命令层为了推导内存预算，复制了三条流水线的队列深度与 limiter 窗口公式，
还靠 `static_assert` 检查队列深度一致。历史上 K=8 曾漏算 4 帧；拓扑改动时，
命令层很容易与流水线内部漂移。

## Decision

### 1. Move-only `InFlightPermit`

`acquire(...)` 返回 `std::optional<InFlightPermit>`。permit 记录
`limiter* + owner + reserved/shared` 类型，析构或 `reset()` 时精确归还，不再根据
owner 状态猜类型，也不再依赖 FIFO 顺序。`pushWithCredit` 把 permit 放进
`item.credit`；push 失败时 item 析构自动归还，不再手写回滚。

credit 随帧移动：

- `CompressPipeline`：`InputFrame.credit` → `OrderedFrame.credit` →
  `ResidentFrame.credit`，writer 写完一帧后局部 permit 析构归还；
- `DecompressPipeline`：同样穿过 reader → decoder → reorder → sink；
- `ParallelParsePipeline`：`ParseItem.credit` → `OrderedItem.credit` →
  `ReadyFrame.credit`，marker 保持空 permit。

`startWorkerStage` 现在把输入对象 `std::move` 给 handler，handler 按值接管并继续
移动 permit。permit 字段用 `std::optional`，使 `MpmcQueue` 的默认构造槽位仍可
编译，同时 marker 等非帧条目可以没有 credit。

### 2. 生命周期顺序是契约

每条流水线都先声明 `InFlightLimiter`，再声明两个 `MpmcQueue`。C++ 逆序析构时队列
先于 limiter 销毁；取消路径中残留在队列里的帧会先析构 permit，再销毁 limiter。
若维持旧声明顺序，队列析构会访问已销毁的 limiter，形成 use-after-free。
`InFlightLimiter` 析构在 debug 下断言 `inFlight_ == 0`。

### 3. 流水线暴露驻留帧窗口

三个 pipeline 各自提供：

- `inFlightFrameLimit(workers)`：两队列可用槽位 + worker 数，供 `run` 创建 limiter；
- `maxResidentFrames(workers)`：预算需要覆盖的驻留帧数。

顺序压缩/解压为 `6 + workers + 1`（含 source-local 一帧）；并行解析保留
`max(6 + K, 6 + 4) + K` 的一致性下限，使 `--parse-workers 0/1` 在低内存下仍与
顺序路径同帧。命令层只调用这些函数，不再复制 queue depth 或 limiter 公式。

## Alternatives considered

- **只把 permit 包一层 RAII、仍按 owner FIFO 释放**：能减少漏还，但保留“先释放
  shared 却释放了 reserved”的状态推断，owner 并发 acquire 时仍会破坏预留语义。
- **permit 使用 `shared_ptr<LimiterState>`**：可让 permit 脱离 limiter 生命周期，
  但引入原子引用计数与额外分配，帧热路径成本高于当前显式生命周期顺序。
- **继续让命令层复制预算公式**：改动最少，但拓扑变化仍要两处同步；历史 K=8 bug
  正是这种漂移的结果。
- **把 `maxResidentFrames` 完全按实际拓扑计算**：K=1/2/3 会改变低内存帧预算，
  破坏 K=0/1 归档逐字节一致门禁；因此并行版本保留默认 encoder 池作为预算下限，
  并在函数注释中说明这是预算策略而非纯实际驻留数。

## Consequences

- 三条流水线不再出现手工 `release` 或 owner 归还分支；permit 类型在编译期禁止复制。
- `InFlightLimiter` 必须先于所有可能持有 permit 的队列/容器声明；这是析构顺序
  约束，破坏时 debug 断言或 sanitizer 会暴露。
- handler 按值接收输入，避免为了移动 permit 再复制帧 payload；worker stage 测试
  仍兼容 `const int&` handler。
- 内存预算公式归流水线所有，命令层不再依赖 `kDefaultQueueDepth` 的内部布局；
  归档字节与既有预算数值保持不变。

## Verification

- `InFlightLimiterTest.PermitRecordsCreditKindWithoutFifoInference`：先释放 shared
  permit 时仍释放 shared 容量，不被 reserved 状态误导。
- `InFlightLimiterTest.MoveTransfersOwnershipWithoutDoubleRelease`：move 后源 permit
  为空，析构只归还一次。
- 既有 `PushWithCredit*` 测试改为带 `credit` 的 item；拒绝/取消路径不泄漏 credit。
- 三个流水线的 `BudgetHelpersNormalizeZeroParallelism` 固定 `parallelism=0` 与 `1`
  的构造归一化一致，以及 `inFlightFrameLimit(4)=10` / `maxResidentFrames(4)=11`
  等拓扑值。
- `clang-debug` / `clang-asan` / `clang-tsan`：22/22 通过；`clang-fuzz` 构建通过。
