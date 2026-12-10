# Agent Note: CI 与本地 clang 版本刻意并存（18 vs 21）

Status: implemented

## Problem

CI（`.github/workflows/ci.yml`）用 clang-18（action 内联 `-s compiler.version=18`），
本地 conan profile 用 clang-21。同一套 C++23 代码经两个大版本编译，存在行为
分叉风险（诊断口径、libc++ 差异、sanitizer 行为）。2026-07 conan 工具链漂移
复盘（`docs/postmortems/2026-07-13-conan-toolchain-drift.md`）之后需要明确立场：
统一到哪一边，还是刻意维持差异。

## Decision

维持双版本并存，不统一。成立前提：项目未使用 clang-21 独有的 C++23 特性
（`<print>`、ranges 补全等），libc++ 18/21 在已用特性上行为一致。

重访触发条件（任一成立即重新统一）：

- 代码开始依赖 clang-21 独有特性；
- sanitizer 或诊断行为出现跨版本差异，导致本地绿 CI 红（或反之）。

## Alternatives considered

- **CI 升到 clang-21** — 对齐最直接，但需引入 apt.llvm.org 源，CI 镜像变重、
  安装变慢；而当时并未观察到实际分叉，收益只是消除假设中的风险，性价比不成立。
- **本地降到 clang-18** — 一致性的反面做法；放弃新版编译器的诊断能力与
  C++23 改进，对练手项目是倒退。

## Consequences

- **收益**：CI 镜像保持轻量；本地持续使用新工具链。
- **代价与已知上限**："本地绿不等于 CI 绿"的风险常驻（clang-tidy/asan/tsan
  版本差）；缓解手段是以 CI 为权威，本地结果仅供参考。一旦用上 21 独有特性
  或观察到跨版本行为差异，必须立即统一，不得拖延。

## Verification

CI workflow 与 `.github/actions/conan-build/` 内联 clang-18；本地 conan profile
为 clang-21；两侧 sanitizer 门禁（`scripts/test.sh clang-asan|clang-tsan`）
目前结果一致。

## 2026-11-08 补充：格式检查的版本陷阱已实际发生

`clang-format` 的返回类型换行策略在 18 / 19 / 21 之间**不一致**：同一份源码在
18.1.3 下合规，在 19.1.7 与 21.1.8 下都会被要求改写（反之亦然）。本机没有
`clang-format-18` 时 `scripts/lint.sh` 会回退到裸 `clang-format`，于是出现
"本地 `format-check` 全绿、CI 全红"：

- 2026-11-08 的 CI 失败正是这个：`src/format/archive.cpp`、`src/main.cpp`、
  `include/fqc/io/fastq_parser.h` 等 9 个文件的返回类型换行是 clang-format 21
  的输出，CI 的 18 要求另一种写法。
- 修复方式：用 **18.1.3**（`uv pip install clang-format==18.1.3` 或
  `scripts/core/install-deps` 装的 `clang-format-18`）重新格式化整个源码树。
- `detect_clang_format` 现在在回退到非 18.x 时向 stderr 告警，避免再次静默漂移。
  校验 CI 一致性的命令：

  ```bash
  find src include tests \( -name '*.cpp' -o -name '*.h' -o -name '*.hpp' \) \
      -not -path '*/build/*' -print0 | xargs -0 clang-format-18 --dry-run --Werror
  ```

教训与上面一致但更具体：**格式器必须与 CI 同版本**，编译器版本分歧可以接受，
格式器不行——它的输出是 CI 的硬门禁输入。

## 2026-12-10 补充：「本地 21」在本机从未真实生效，已恢复

审计发现本机 `/usr/bin/clang` 是指向 llvm-18 的硬链接（2024-03 系统安装以来
未变），而 preset 与 conan profile 的 `[buildenv]` 用的都是无版本 `clang/clang++`——
**本地构建实际一直是 clang-18**，上文"本地 conan profile 用 clang-21"只有
profile 标签为真，编译器二进制从来不是 21。依赖缓存因此长期处于
"标签 21、实际 18 构建"的错配状态（正是 `2026-07-13-conan-toolchain-drift`
postmortem 的 ABI 误标类）；只因依赖与项目实际都由同一个 clang-18 编译，
实践一致，才没有爆发实际问题。

恢复方式（用户拍板"恢复并存"而非统一为 18）：

- 用户级符号链接 `~/.local/bin/clang{,++} → clang{,++}-21`（`~/.local/bin`
  在 PATH 中先于 `/usr/bin`，与既有 `~/.local/bin/clang-format` 覆盖同一模式，
  无需 sudo）；preset 无需改动——无版本编译器名正是 CI（只装 18）与本地
  共用同一组 preset 的设计。
- conan 依赖用 `--build='*'` 全部以真 21 源码重建（避免 18/21 libc++ 混链），
  旧构建目录保留为 `build/*.bak-clang18` 供对照，可由人工删除。
- 教训：「环境状态」不会自动维持——决策笔记写的是意图，机器现实会静默漂移
  （或从未到位）。涉及编译器身份的验证不能只看 profile 标签，要看
  `clang --version` 的实际解析结果；构建日志里的 `Compiler: Clang x.y.z`
  才是事实源。
- 验证（2026-12-10）：构建日志 `Compiler: Clang 21.1.8`；clang-debug 全量
  重建 22/22 测试通过；clang-21 诊断下零编译告警。
