# Agent Note: C++23 热路径与跨线程日志收尾

Status: implemented

## Problem

审计发现几处局部但明确的现代 C++/并发细节：

- `readPackedSequence` 先用 `'A'` 填满整条 `std::string` 再逐碱基覆写，解码循环
  也没有利用编码侧已有的 4 碱基/字节对称性；异常碱基校验另做一份 30 字符线性表。
- `advanceGlobalChecksumImpl` 为 8 字节载荷创建并 `reserve` 一个 vector，每帧一次
  不必要的堆分配。
- `ParallelParsePipeline::run` 未标 `const`，与另外两条流水线不一致。
- 全局日志阈值是普通 `Level`；CLI 当前只在启动线程前写一次，但库形态下并发修改
  会构成数据竞争。

## Decision

- `readPackedSequence` 改用 C++23 `std::string::resize_and_overwrite`，按 4 碱基
  一组解包；尾数走同一个 `codeBase`。`validIupacBase` 复用 256 字节
  `kBaseCodes` 查表，删除重复 IUPAC 字符串。
- `advanceGlobalChecksumImpl` 使用栈上 `std::array<std::uint8_t, 8>`，按小端写入后
  直接交给 `XXH64`。
- `ParallelParsePipeline::run` 标记 `const`。
- `fqc::log::threshold` 改为 `std::atomic<Level>`，读写使用 relaxed 序；main 在
  启动线程前 `store`，emit 每次 `load`。

## Alternatives considered

- **只把 `validIupacBase` 改成线性扫描的 constexpr 特判**：异常碱基本来就稀少，
  性能影响可忽略；查表是为了消除两份 IUPAC 列表漂移，不是追求微基准。
- **保留 vector 版 checksum 编码**：每帧 8 字节分配很小，但改成栈数组更短、更直观，
  没有兼容性成本。
- **日志阈值保持普通变量**：当前 CLI 生命周期内没有并发写，但库头文件暴露可变全局；
  relaxed atomic 的成本远低于日志格式化本身，换来确定的无数据竞争语义。
- **为这些局部改动做端到端 A/B**：不改变归档字节或同步协议，测量噪声大于预期收益；
  由 round-trip、frozen fixture 与 sanitizer 证明语义不变。

## Consequences

- 归档字节与解码结果不变；序列解码少一次整串 `'A'` 初始化，checksum 少一次小堆分配。
- `threshold` 的赋值语法从 `=` 改为 `.store(..., relaxed)`；仓库内唯一调用点已同步。
- `ParallelParsePipeline::run` 的调用兼容性不变（非 const 对象仍可调用）。
- 这些改动是局部收尾，不作为端到端吞吐结论。

## Verification

- `ArchiveTest`、`FrozenFixtureTest`、`MaxArchiveTest`、`RefArchiveTest` 全部通过。
- `clang-debug` / `clang-asan` / `clang-tsan`：22/22 通过；archive fuzz 15 秒参数
  788,808 runs 无崩溃。
