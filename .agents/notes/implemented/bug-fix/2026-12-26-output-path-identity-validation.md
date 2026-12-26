# Agent Note: 输出路径身份校验覆盖别名与 paired mate

Status: implemented

## Problem

压缩/解压命令只允许用 `inputPath == outputPath` 的词法相等阻止同文件输入输出。
`./file`、符号链接或硬链接都能绕过；配合 `--force` 时，输出发布阶段可能替换仍在
读取的输入文件。paired 模式只检查 primary input，`matePath` 与 output 指向同一文件时
也没有防护。

同一逻辑在 `archive_engine.cpp` 与 `max_ratio_engine.cpp` 中各复制一份；max-ratio
版本还使用会抛异常的 `std::filesystem::exists` 重载，违背库代码通过 `Result` 汇报
错误的约定。

## Decision

新增 commands 内部共享的 `output_validation`：

- `validateOutput` 统一处理空路径、已存在输出的 overwrite 保护与 primary input/output
  身份检查；
- `validateInputOutputDistinct` 供 paired mate 等附加输入复用；
- 两端都不是 `-` 且都存在时，用 `std::filesystem::equivalent` 的 `error_code` 重载识别
  `./`、符号链接与硬链接别名；所有 filesystem 错误都转成 `Result`；
- `ArchiveEngine` 与 `MaxRatioEngine` 的 compress/decompress 都走同一实现，paired compress
  额外校验 mate。

这仍是 preflight best-effort，不声称消除文件系统 TOCTOU race。

## Alternatives considered

- **只做词法 `weakly_canonical` 后比较**：能处理 `./` 与部分符号链接，但对不存在的输出、
  硬链接和路径规范化失败都语义复杂；`equivalent` 直接比较文件身份，边界更清楚。
- **把校验塞进 `OutputTransaction`**：transaction 的职责是临时文件与原子发布，不知道
  primary/mate 输入集合；放进去会扩大抽象职责。
- **用 OS 独占打开或锁文件彻底防 race**：能进一步缩窗口，但引入平台相关文件锁语义；
  对个人 CLI 的 preflight 防护来说复杂度不成比例。

## Consequences

- 收益：`--force` 下 `./`、symlink、hard link 不再能绕过同文件禁令；paired mate 也被
  覆盖；max-ratio 与主线命令不再各自漂移。
- 收益：filesystem 检查统一走 `error_code`，不会再从库代码抛出异常绕过 `Result` 错误流。
- 代价：每次命令多几次 `stat` 系统调用，相对压缩/解压 I/O 可忽略。
- 边界：校验后到输出发布前，外部进程仍可能替换路径；要彻底关闭该 race 需要平台相关
  打开/重命名协议，本轮刻意不做。
- 验证：`ArchiveEngineTest.RejectsOutputAliasingInputThroughLexicalDot`、
  `RejectsOutputSymlinkToInput` 与 `RejectsOutputHardLinkToPairedMate`；`./scripts/test.sh clang-debug` 22/22 通过。
