# Agent Note: clang-tidy 门禁单源化（CI 调 lint.sh、src 范围对齐、并行化）

Status: implemented

## Problem

clang-tidy 门禁存在两套独立实现且已多处漂移：

1. **文件集漂移**：CI `clang-tidy` job 内联 `find src -name '*.cpp' | xargs`（只扫
   src/）；`lint.sh lint` 扫 src+tools（仅排除 quality_probe）。本地比 CI 严，
   方向与"CI 是权威门禁"相反。
2. **参数漂移**：lint.sh 传 `--header-filter/--exclude-header-filter/--system-headers`
   CLI 旗标，CI 内联命令什么旗标都不传、只依赖 `.clang-tidy` 配置。
3. **tools/ 半套门禁从未真正生效**：实证（clang-tidy-19 全量扫描）显示
   ratio_probe/ref_archive 存在多个跨版本稳定告警（`bugprone-unchecked-optional-access`、
   `cppcoreguidelines-pro-type-const-cast`、`misc-const-correctness` 等），
   在 clang-tidy-18 下同样是红；也就是说若把 CI 扩到 lint.sh 的文件集，
   门禁立即被打破——tools/ 从来就没有绿过，lint.sh 注释自称查"生产
   translation units"却包含 tools/，更像历史意外而非刻意决策。
4. lint.sh 串行跑全量，直接照搬到 CI 会比现有并行内联慢数倍。

## Decision

1. **CI 改调 `./scripts/lint.sh lint clang-debug`**，删除内联实现——门禁只有
   一份实现，文件集/并行/失败语义都在 lint.sh 维护。
2. **lint.sh 的 `find_lint_sources` 收敛为 src/ only**，与 CI 一贯的实际门禁
   范围对齐：tools/ 是开发期实验工具（不安装、不进发布产物、按 Phase 演进
   重写），不以生产门禁约束；格式检查（`find_all_sources`）仍覆盖 tools/。
3. **lint.sh 并行化**（xargs 每核一进程，逐文件收集输出避免交错，任一失败
   xargs 以 123 退出保持门禁语义），CI 延迟不退化。
4. **丢掉的 CLI 旗标**：`--header-filter/--exclude-header-filter/--system-headers`
   与 `.clang-tidy` 的 `HeaderFilterRegex`（已限定 src|include）+ `SystemHeaders: false`
   功能重复，配置即单源，不再双份指定。
5. 检查集、`WarningsAsErrors='*'`、clang-tidy-18 版本锚定全部不变。

## Alternatives considered

- **CI 扩到 src+tools（向 lint.sh 旧范围对齐）** —— 需要先修复 tools/ 的
  全部存量告警，其中 `readability-function-cognitive-complexity` 要求重构
  实验代码的控制流，侵入性大且这些代码按 Phase 3 计划会重写；为一层从未
  绿过的半套门禁投入，收益不成比例。若未来 tools/ 某组件转为正式产物，
  届时再纳入门禁。
- **保留 tools/ 扫描但降级为软报告** —— 又是一种"半套门禁"：没有消费者
  的告警输出等于噪音，违反 KISS。
- **detect_clang_tidy 增加其他版本回退（19/21）** —— 实证否决：
  clang-tidy-19 对当前 src/ 全量红（`modernize-use-designated-initializers`、
  `readability-math-missing-parentheses` 等新/增强检查，CI-18 不报），
  版本回退会让本地门禁在干净代码上常绿失败，比没有门禁更糟。维持 18 硬
  锚定；本地无 clang-tidy-18 时 lint 不可用是既有状态（装
  `clang-tidy-18` 即可恢复），preflight 本来也不含 lint 步骤。

## Consequences

- **收益**：门禁一份实现，漂移类问题（文件集、旗标）在结构上消除；
  lint.sh 注释与行为一致（"生产 translation units"名副其实）；修复了
  并行化重写中发现的 shell 嵌套引号陷阱（内层单引号截断外层单引号串
  导致 `\n` 退化为 `n`）——用 mock 验证了两条路径。
- **代价与已知上限**：tools/ 不再有哪怕名义上的静态分析覆盖（实际上
  此前也从未生效）；clang-tidy 版本仍以 18 为唯一口径，本地缺 18 时
  lint 步骤不可用的状态不变。

## Verification

mock clang-tidy 验证门禁机制：失败路径（告警文件非零退出）正确聚合为
门禁失败且逐文件输出不交错、噪声行被过滤；成功路径输出 "Lint check
passed." 退出 0。`bash -n` 语法通过；ci.yml YAML 解析通过；
`./scripts/preflight.sh` 全量通过。CI 实际运行效果待下次 push 验证
（conan-build configure 后 compile_commands.json 位于 build/clang-debug/
顶层，`resolve_cmake_build_dir` 第一分支即命中，与原内联 `-p` 路径一致）。
