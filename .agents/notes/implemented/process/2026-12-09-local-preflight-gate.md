# Agent Note: 本地 preflight 预检入口

Status: implemented

## Problem

仓库的快速质量门禁（format、notes、shell/YAML 语法、构建、测试）分散在多个脚本里，
push 前没有一个统一入口；开发者容易跳过本地检查，push 后等 CI 十几分钟才发现
format 或 notes 这类秒级可检的问题。讨论中曾出现"个人项目是否把 CI 全搬到本地"
的想法——前提已被证伪（public 仓库 GitHub Actions 无分钟数限制；分支保护的
9 个必需检查必须由 GitHub 侧上报），但本地预检对迭代速度的价值真实存在。

## Decision

新增 `scripts/preflight.sh` 作为 push 前一键预检，全部为仓库现有检查的聚合，
不引入新依赖、不复制 CI 逻辑：

- 秒级检查（fail-fast，按修复成本排序）：`git diff --check HEAD` 加 untracked
  文件的 `git diff --no-index --check` 对照扫描、`bash -n scripts/*.sh`、
  workflow/action YAML 解析、CMakePresets JSON 解析、`lint.sh format-check`、
  `notes.sh verify`。
- 默认追加 `clang-debug` 增量构建与测试；`--quick` 只跑秒级检查（文档迭代）；
  `--asan` 追加 sanitizer 套件（较慢）。
- PyYAML 缺失时 YAML 检查降级为 warning 跳过而非失败：它是开发机便利工具，
  权威验证在 CI。

分工边界不变：本地预检抓快速问题，GitHub CI 跑权威全量矩阵（sanitizer 全量、
fuzz、coverage、musl 容器、release-build）。sanitizer/fuzz/musl 容器检查有意
不放进默认套件——它们在 CI 的环境纯净性下才有意义，本地重复成本高、收益低。

## Alternatives considered

- **git pre-push hook 自动挂入**：hooks 不进版本控制，clone 后需手动安装，
  个人项目容易在不同机器间漂移；显式脚本入口更诚实。需要的人可自行
  `ln -s ../../scripts/preflight.sh .git/hooks/pre-push`。
- **本地完整复刻 CI 矩阵**：sanitizer/fuzz/coverage/musl 容器全部本地跑——
  每次 push 成本超过 30 分钟，远超收益；且 docker musl 等负环境依赖干净
  userland，本地复现价值低。
- **用 make/just 等任务运行器**：引入新依赖只为一个入口脚本，不值得。

## Consequences

- push 前有了一个统一本地入口，但它是便利层不是新门禁：不执行它的改动不会
  被任何机制阻止，纪律仍靠维护者习惯；GitHub CI 的权威门禁地位不变。
- 秒级检查集合固定在脚本内，未来新增快速检查（例如新的 spec 校验）需要
  手动同步进 preflight.sh，存在与 CI 漂移的风险——接受，因为漂移方向只会是
  CI 更严格，不会产生"本地绿、CI 红"以外的失败模式。
- untracked 扫描尊重 `.gitignore`，但会逐文件读取未忽略的新文件；把大型二进制
  临时产物留在仓库根目录且不加 ignore 会拖慢预检。这是有意的保守取舍——宁可
  提示开发者整理临时产物，也不让未跟踪文本绕过 whitespace/conflict-marker 检查。

## Verification

- `./scripts/preflight.sh --quick`：6 项秒级检查全绿（约 1 分钟）。
- `./scripts/preflight.sh`：快速项 + clang-debug 增量构建 + 22/22 测试全绿。
- 脚本自身通过 `bash -n` 与 preflight 的自检（shell 语法检查覆盖 `scripts/*.sh`）。
- untracked 扫描的正反验证：干净新文件静默通过；含行尾空白、`<<<<<<<` 冲突标记、
  以及以 `-` 开头文件名的新文件均能触发失败并打印具体行。
