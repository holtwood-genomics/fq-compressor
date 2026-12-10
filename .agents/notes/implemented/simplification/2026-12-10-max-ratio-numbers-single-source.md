# Agent Note: max-ratio 实验数字单源化

Status: implemented

## Problem

`2026-09-27-doc-single-source-pass` 已确立"实测数字的唯一权威源是基准台账，
根文档只放指针"的规则，但 2026-11-15 max-ratio 集中开发期间同一模式在实验
数字上重演且更甚：同一批测量数字（22.646× / 20.650× / 4,547,935 B /
792,217 B / mate_deltas=277,453/298,974 / alignment −17.10% / ID −99% …）
以**略微不同的子集**散布于 README「同类工具对比」（约 15 行密集数字墙）、
ARCHITECTURE「max-ratio 实验原型」、ALGORITHM「最高压缩比专项」三个根文档，
加上 baselines 8 篇、one-pager、roadmap、survey、design、tools/ref_archive/README
共 9+ 处。目前尚未漂移只是因为全部写于同一轮集中开发；Phase 3 落地时需要
同步改多处，按单源化改造前的既有前科（53/182 vs 148.84 MiB/s 不一致）必然
漂移。

## Decision

把 2026-09-27 的规则延伸到 max-ratio 实验数字，按文档职能分层：

- **证据层**（唯一事实源）：`docs/max-ratio-baselines/` 各篇 —— 不动。
- **摘要交付物**：`docs/max-ratio-one-pager.md` —— 不动，它就是为面试/报告
  浓缩数字而存在的。
- **根文档**（README / ARCHITECTURE / ALGORITHM）：删除全部测量数字，保留
  机制描述（paired 锁步 block、zigzag 坐标 delta、idCodec 自适应 front coding、
  CIGAR 编辑脚本、literal 回退）与状态边界（实验入口 opt-in、格式未冻结、
  `S/H/N/P` 未实现），数字一律改指 baselines 与 one-pager。README 顶部
  blockquote 的 22.646×/20.650× 头条**刻意保留**：它是项目电梯陈述的钩子，
  两份副本（banner + one-pager）的漂移风险可控，与"数字墙"性质不同。
- **max-ratio 专题文档簇**（design/survey/roadmap/tools README）：本轮不动。
  这些文档本身就是围绕实验的论证/设计/使用记录，数字在其中承担论证职能，
  且 Phase 3 落地时无论如何要随实验进展重写。CHANGELOG/journey/reviews/
  postmortems 是时点快照，永不回改。

顺带修复：ALGORITHM.md 重写时发现 Phase 2.2/2.3 契约链接原本只存在于被删的
数字段落内，已改为在机制描述后直接内联三个 openspec 契约链接；
`docs/building.md` 的本地 preset 列表补全 clang-fuzz/clang-coverage/
clang-release-portable。

## Alternatives considered

- **全部 9+ 处一次性单源化** —— 专题文档簇的数字是论证材料而非副本，
  强行指针化会破坏 design 的证据矩阵与 survey 的差距分析；且 Phase 3
  会重写这批文档，现在投入是浪费。根文档的数字则纯粹是副本，无论证职能。
- **README banner 也删数字只留指针** —— README 是项目门面，头条数字是
  标准实践；风险是 Phase 3 后需同步两处（banner + one-pager），可接受。
- **ARCHITECTURE/ALGORITHM 完全删掉 max-ratio 节** —— 实验引擎的结构性
  事实（格式族、机制、与 v2 的隔离关系）是架构/算法文档的正当内容，
  删了会让读者不知道这条线存在；只删数字。

## Consequences

- **收益**：实测数字回到唯一事实源；README 同类工具对比节从 15 行数字墙
  收敛为 8 行机制+状态+指针；ARCHITECTURE/ALGORITHM 同理。Phase 3 落地时
  只需更新 baselines 与 one-pager（以及专题簇自身）。
- **代价与已知上限**：读者需一次跳转才能看到数字。专题文档簇内的重复
  仍然存在（刻意保留，见上），若未来这些文档长期化而不再随 Phase 重写，
  需要重新评估。

## Verification

`rg "4,547,935|9,678,812|792,217|mate_deltas|5\.087×|8\.165×" README.md
ARCHITECTURE.md ALGORITHM.md` 无命中；编辑后四份文档的死链机检通过
（含新增的三个 openspec 契约链接）；README 各节锚点未变。
