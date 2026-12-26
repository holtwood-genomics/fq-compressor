# Agent Note: 共享输出事务与 max-ratio 输出清理

Status: implemented

## Problem

`ArchiveEngine` 与 `MaxRatioEngine` 各自复制了 `OutputTransaction`、`openOutput`
和 `writeFastqRecord`。两份已经漂移：max 版本的 `validateOutput` 使用会抛异常的
`std::filesystem::exists`，违背 `Result` 错误流；输出事务的提交行为也各写一套。

`src/format/max_ratio.cpp` 又使用普通 `std::vector<std::uint8_t>`，绕过了项目已经
建立的 `NoInitAllocator` 字节缓冲约定；`quality_codec` 与参考压缩工具同样保留
普通 vector。max reader 的 4× 序列展开估算已由共享的 `logicalStreamDecodingPeak`
覆盖，但缓冲零初始化仍不一致。

## Decision

### 1. 共享命令层输出支持

新增 `src/commands/output_support.{h,cpp}`（`fqc::commands::detail`）：

- `OutputTransaction`：临时文件、原子 rename、失败清理与 `--force` 发布；
- `openOutput`：普通文件二进制输出或 stdout；
- `writeFastqRecord`：规范 LF FASTQ 写出与流失败检查。

`ArchiveEngine` 和 `MaxRatioEngine` 的 compress/decompress 都走同一实现；max 路径
不再拥有独立事务类，也不会再从库代码抛 filesystem 异常。

### 2. 实验路径恢复 NoInitAllocator

- `src/format/max_ratio.cpp` 的 `Bytes` 改为 `ByteBuffer`；
- `FqzQualityResult::bytes` 与 `decompressFqzQuality` 返回 `ByteBuffer`；
- `tools/ref_archive` 的 `Bytes` 同步改为 `ByteBuffer`。

这样 max 容器、fqz 质量编解码与参考工具都遵循“resize 后立即覆写、免值初始化”
的字节缓冲约定；归档字节不变。

### 3. 保留实验命令，选择方案 B

没有把 `max-compress` / `max-decompress` / `max-verify` 移出主 CLI 或默认关闭
构建；ADR-0003 明确把它们定义为 opt-in 实验入口，移除属于产品范围决策。当前选择
先消除重复实现、异常漂移与内存约定不一致。

`max_ratio.cpp` 仍保留局部 `Cursor` / `appendU*` 原语，没有为此抽出共享编码头：
`docs/reviews` 的 F-3 已明确否决为可测试性拆 `archive.cpp` 原语，当前重复量不足以
推翻该结论。

## Alternatives considered

- **方案 A：移到 tools 或 `FQC_BUILD_EXPERIMENTAL` 默认 OFF**：能让主二进制更聚焦，
  但会改变已发布实验命令与 ADR-0003 的 CLI 面；需要单独的产品/ADR 决策，不能借
  清理重复顺手删除。
- **保留两份输出事务，只修 max 的异常重载**：改动更小，但下一次新增输出规则仍要
  两点同步；共享小文件只包含已有稳定职责，不引入新框架。
- **把 Cursor/appendU* 抽成公共头**：会重走 F-3 已回退的 header-only 原语路线，
  增加编译与依赖面；当前 max 实验路径的局部副本不构成维护瓶颈。
- **继续用普通 vector**：NoInitAllocator 已是项目字节缓冲统一约定，实验路径绕过
  会让后续内存分析和基准再次出现两套语义。

## Consequences

- 删除两份重复输出事务与写出函数，max 路径的 overwrite/失败清理行为与主线一致。
- `fqc::format::FqzQualityResult::bytes` 与 fqz 解码返回类型改为 `ByteBuffer`；
  项目不承诺稳定 C++ ABI，调用方按 `.data()/.size()/std::span` 使用不受影响。
- max 容器读取/解码的大块载荷不再先零初始化；压缩字节与 round-trip 不变。
- 实验命令仍留在主 CLI，后续若决定降级为默认 OFF，需另开 ADR 变更。

## Verification

- `ArchiveEngineTest`、`MaxArchiveTest`、`RefArchiveTest` 全部通过；`ref_archive`
  使用 ByteBuffer 后的测试与 round-trip 一致。
- `clang-debug` / `clang-asan` / `clang-tsan`：22/22 通过；`clang-fuzz` 构建通过。
