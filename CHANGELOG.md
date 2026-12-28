# 变更记录

## [未发布]

### 修复

- **FASTQ 有界行扫描收口**：顺序 parser 与并行边界对齐共享固定 64 KiB scratch
  的分块行扫描器，去掉逐行 64 KiB 清零；超长行先限流再入账/排空，底层流硬错误
  不再折叠成干净 EOF。详见
  `.agents/notes/implemented/bug-fix/2026-11-08-bounded-fastq-line-read.md`。
- **输出路径身份校验**：`./`、符号链接与硬链接别名不再能绕过 input/output 同文件
  禁令，paired mate 也纳入校验；archive/max-ratio 共用同一 `error_code` 实现。
  详见 `.agents/notes/implemented/bug-fix/2026-12-26-output-path-identity-validation.md`。
- **fqc-max/v1 读取端加固**：块头两处 reserved 字段非零即 fail-closed；单块内存
  估算计入解码后的字符串载荷、packed sequence 4× 展开与 fqzcomp quality 临时副本。
  详见 `.agents/notes/implemented/bug-fix/2026-12-26-max-reader-memory-and-header-hardening.md`。
- **FASTQ 单行上限与 `--memory-limit` 联动**：按非预留预算和潜在活跃 reader 数推导
  单行上限（双端按 primary + mate = 2），采样、顺序/并行 worker 与 max-ratio parser
  共用同一值；默认 16 GiB 仍被 64 MiB 封顶，64 MiB 下双端/K=4 分别收紧为 1.5 MiB /
  768 KiB。详见
  `.agents/notes/implemented/bug-fix/2026-12-26-memory-limit-linked-line-cap.md`。
- **并行解析的记录间空行所有权**：chunk 边界落在两条记录之间的空行段时，不再把
  下一条记录同时发给两个 parser worker 造成静默重复；所有权改按空行后的真实
  header 起点判定。决策细节见
  `.agents/notes/implemented/bug-fix/2026-12-28-parallel-blank-line-chunk-ownership.md`；
  → 详见 [docs/postmortems/2026-12-28-parallel-blank-line-duplicate.md](docs/postmortems/2026-12-28-parallel-blank-line-duplicate.md)

### 性能

- **前向解析切换批量缓冲扫描（`kBuffered`）与显式 profile 跳过采样**：
  - `BoundedLineReader` 新增 `LineBufferMode::kBuffered`，复用已有 64 KiB 缓冲以
    `read() + std::memchr` 替代 libc++ 逐字节 `istream::getline`，接入压缩、并行
    解析与 max-ratio 三条前向解析路径（对齐扫描与 `auto` 采样保持 `kUnbuffered`）。
    128 MiB realistic 同窗口 A/B（`--profile auto`，归档逐字节一致）：顺序路径
    +40.1%（207.5 → 290.7 MiB/s），并行 K=4 +15.0%（335.6 → 385.9 MiB/s）。
  - 显式指定 `--profile` 时跳过主线程采样，直接从字节 0 启动流水线，消除长读小文件
    被采样整份吞掉而无法触发并行解析的问题。256 MiB realistic × 5 同窗口 A/B（两项
    叠加）：Illumina 364.20 → 440.87 MiB/s（+21.1%），ONT 328.20 → 853.33 MiB/s
    （+160.0% / 2.60×），压缩比与 round-trip 逐字节一致。
  详见 `.agents/notes/implemented/architecture/2026-12-27-buffered-bounded-line-reader.md`
  与 `.agents/notes/implemented/architecture/2026-12-27-skip-sampling-for-explicit-profile.md`。

- **压缩常驻内存下降**：高压缩率 zstd payload 入队前回收 `ZSTD_compressBound`
  冗余 capacity；profile sample 改为按值移交并逐条 move 消费，不再深拷贝第二份。
  realistic A/B 中，capacity 修复使 compress maxRSS 下降约 5–9%；在其基础上
  sample move 于 64 MiB 输入再降约 9–21%（ONT 长读最明显）。压缩比与 round-trip
  字节完全一致，吞吐差异未超过当前测量噪声。详见
  `.agents/notes/implemented/simplification/2026-12-26-compressed-stream-capacity-reclaim.md`
  与 `.agents/notes/implemented/simplification/2026-12-26-profile-sample-move-ownership.md`。

- **解码/日志热路径收尾**：`readPackedSequence` 改用 `resize_and_overwrite` 与
  4 碱基解包、异常碱基复用查表；全局校验和去掉 8 字节堆分配；日志阈值改为
  relaxed atomic。归档字节不变。详见
  `.agents/notes/implemented/simplification/2026-12-26-cxx23-hot-path-polish.md`。

### 重构

- **InFlightPermit 与驻留帧预算单源化**：move-only permit 记录 credit 类型并随帧
  穿过队列/worker，writer 写完后自动归还；三条流水线暴露 `maxResidentFrames` /
  `inFlightFrameLimit`，命令层不再复制队列深度与 limiter 公式，并确保 limiter
  晚于队列析构。详见
  `.agents/notes/implemented/architecture/2026-12-26-inflight-permit-and-frame-budget-single-source.md`。
- **共享输出事务与 max-ratio 输出清理**：archive/max 共用 `OutputTransaction`、
  `openOutput`、`writeFastqRecord`；max 容器、fqz 质量编解码与参考工具统一改用
  `ByteBuffer` 恢复 NoInitAllocator。实验命令保留在主 CLI（方案 B，未改 ADR 范围）。
  详见 `.agents/notes/implemented/simplification/2026-12-26-shared-output-support-and-max-cleanup.md`。

### 测试

- **并行边界对齐差分 fuzz**：在现有 parser fuzz harness 中收集顺序记录起点，随机
  切分后对照 `findFirstRecordStart` 的返回偏移与后缀解析结果；CI/nightly 入口不变。
  详见 `.agents/notes/implemented/testing/2026-12-26-parallel-alignment-differential-fuzz.md`。

### 删除

- **KISS 审计清理无消费方死代码**（净删 175 行）：`GzipStreamBuf` 的 move 语义
  （生产无任何 move 路径，改为显式 immobile，move-loss postmortem 的 bug 类在
  编译期不再可能复现）；扩展名压缩格式探测及 1 字节文件回退分支（仅影响病态
  输入的报错分类）；`CompressionFormat::kUnknown` 死枚举值；`FastqParser` 的
  `lineNumber()`/`recordNumber()` 访问器、`ReadRecord::length()` 等零消费方表面；
  `main.cpp` 与 `format/max_ratio.h` 双份事实源的 max 默认值常量改为单源。
  决策与保留项论证见 `.agents/notes/implemented/simplification/2026-12-10-kiss-audit-dead-code.md`。

### 文档

- **README 文档索引表压缩**：max-ratio 实验簇的 18 行逐 Phase 深链收敛为 4 行
  （设计、一页纸、baselines 目录、开发工具）；逐 Phase 实测与契约经
  baselines 各篇内联链接传递可达，不再在前门索引重复展开。
- **max-ratio 实验数字单源化**：README/ARCHITECTURE/ALGORITHM 三个根文档中的
  测量数字（归档字节数、压缩比、mate delta 计数等，五处不同子集重复）全部归位
  `docs/max-ratio-baselines/` 与一页纸总结，根文档只保留机制描述与状态边界；
  延续 `2026-09-27-doc-single-source-pass` 确立的规则。`docs/building.md` 本地
  preset 列表补全。决策见 `.agents/notes/implemented/simplification/2026-12-10-max-ratio-numbers-single-source.md`。
- README 的 fully static 发布口径改为“从 v0.2.2 起”的现在时表述；`docs/building.md`
  的 portable Release Conan 命令改为按本机 clang major 动态填 `compiler.version`，
  避免非 clang-18 用户照抄后生成错误 ABI 的依赖缓存。

### 构建

- **clang-tidy 门禁单源化**：CI `clang-tidy` job 删除内联实现，改调
  `./scripts/lint.sh lint`（文件集、并行、失败语义一份实现）；`lint.sh` 扫描
  范围收敛为 src/ 生产源（tools/ 实验工具从未通过门禁、不以生产标准约束，
  格式检查仍覆盖），并改为每核一进程并行分析。决策见
  `.agents/notes/implemented/process/2026-12-10-clang-tidy-gate-single-source.md`。
- **preflight whitespace/conflict-marker 检查覆盖 untracked 文件**：`git diff --check HEAD`
  只看已跟踪变更，新增但未暂存文件中的行尾空白与冲突标记曾在本地预检漏检；现用
  `git diff --no-index --check` 对 untracked 文件逐项对照空文件检查。

## [0.2.2] - 2026-12-09

### 构建

- **Release 改为 fully static 单文件**：`clang-release-portable` 对产品 `fqc` 目标
  使用 `-static -Wl,--strip-all -rtlib=compiler-rt -unwindlib=libunwind`，glibc 与 LLVM
  runtime 全部静态链入，产物在 musl-only userland 直接运行。CI 与发布 workflow 用
  `scripts/check_portable_runtime.sh` 拒绝任何 `INTERP` 动态解释器，并在固定 digest
  Alpine/musl 容器内执行 smoke / 完整 round-trip；Release 资产新增
  `RUNTIME_VERSIONS.txt` 记录构建侧 glibc/LLVM runtime 包版本，用于 glibc CVE 回溯
  与重建对照。曾评估 pinned Zig + glibc 2.17 动态基线替代路线并实测否决：
  `zig cc` 会把 `-O3` 静默降级为 `-O2` 且 thin-LTO 后端优化级别不可控，54 MiB
  真实语料上压缩吞吐回退约 30%（详见决策笔记）。
- **本地 push 前预检入口**：新增 `scripts/preflight.sh`，一键串行跑 whitespace/
  shell/YAML/JSON 语法、clang-format、笔记门禁与 `clang-debug` 增量构建测试；
  `--quick` 只跑秒级检查，`--asan` 追加 sanitizer 套件。
- **搬迁后的构建诊断**：`build.sh` / `test.sh` 检测 CMake cache 中过期源码路径，
  直接报告仓库搬移导致的 stale build directory，而不是让 Ninja 在旧路径失败。

### 开源卫生

- 修正 `CODEOWNERS` owner、`conan.lock` diff 属性、Pages 压缩比口径与第三方许可证
  声明（补 htscodecs、LLVM runtime 与静态链入 glibc 的 LGPL 声明）；8 个已完成 max-ratio
  与 fully-static-portable-release OpenSpec changes 移入 `openspec/changes/archive/`，
  并同步全仓引用。
- **glibc 漂移值守**：新增 `runtime-watch` 每周 workflow，对比最新 Release 资产
  `RUNTIME_VERSIONS.txt` 记录的 libc6 版本与 ubuntu-24.04 archive candidate，
  漂移时自动开 issue 提醒评估重发（fully static CVE 响应链路的自动化一环）。

## [0.2.1] - 2026-11-19

### 构建

- **Release SHA256SUMS 路径修正**：校验和改为在 `dist/` 内生成，条目为 `fqc`，
  与 GitHub Release 上传后的扁平资产名一致；此前条目为 `dist/fqc`，下载资产后
  无法直接 `sha256sum -c SHA256SUMS`。
- **发布 provenance**：Release workflow 为发布资产生成 build provenance attestation，
  并启用 Scorecard 分析；本版本是首个使用修正后发布流程的版本。

## [0.2.0] - 2026-11-18

### 新增

- **Phase 2.3 真实 WGS paired-end 参考归档（`SRR14724532` R1+R2 + 完整 hg38）**：
  新增 `compress --mate/--mate-paf` 与 `decompress-paired`，R1/R2 锁步、同 block 交错，
  R2 在同 contig 时存相对 R1 的 zigzag `targetStart` delta；全局头 flags bit0 与
  per-read `MATE_DELTA` bit4 仅为实验扩展，旧单端归档仍可读。真实 R1/R2 各 298,974
  reads（各 99,934,080 B）上，两个单端 `fqmr` 之和 9,678,812 B（20.650× raw）降到
  **8,825,785 B（22.646× raw）**，节省 853,027 B（8.813%）；`mate_deltas=277,453`
  （92.80%），alignment 流 4,939,473 → 4,094,927 B（−17.10%），quality 4,709,728 →
  4,711,904 B（+0.046%），ID 7,399 → 6,880 B。`verify`、`decompress-paired` 与 R1/R2
  `cmp` 通过，重复压缩 SHA 一致；新代码重压旧 R1 归档逐字节一致。**边界**：external
  reference/PAF 不计入；不是完整 30× paired run；不是跨 mate 质量/ID 联合模型。→ 详见
  `docs/max-ratio-baselines/2026-11-15-real-wgs-paired.md`、
  `openspec/changes/archive/2026-11-15-max-ratio-paired-end/design.md`、
  `.agents/notes/implemented/architecture/2026-11-15-max-ratio-paired-end.md`

- **真实 WGS 参考归档验收（`SRR14724532` R1 + 完整 hg38）**：用 298,974 条真实 WGS
  R1 头部 reads（99,934,080 B）和完整 UCSC hg38 参考，完成
  `FASTQ + PAF + external reference → fqc-max-ref/v1 → verify → decompress → cmp`。
  修复 soft-masked 参考小写 `a/c/g/t` 被误判为 mismatch 的问题后，mapped 从
  109,476/298,974 升到 **296,343/298,974（99.1%）**，归档 **4,547,935 B
  （21.974× raw）**；quality 2,181,008 B、alignment 2,352,120 B、ID 3,701 B；
  `verify` 与 `cmp` 通过，重复压缩逐字节一致。同一切片 gzip -6 为 21,097,162 B
  （4.737×）、zstd -19 16,463,409 B（6.070×）、当前 fast 路径 16,811,413 B
  （5.944×）、CRAM 5,929,273 B（16.854×）。**边界**：PAF/参考不计入主口径；
  若计入 PAF 为 1.865×，若把完整 3.27 GB 参考计入该小切片为 0.0305×；这是单 R1
  头部，不是完整 30× run；paired 小切片另见
  `docs/max-ratio-baselines/2026-11-15-real-wgs-paired.md`，跨 mate 联合模型和外部工具
  同数据结论仍未完成。→ 详见
  `docs/max-ratio-baselines/2026-11-15-real-wgs-srr14724532.md`、
  `docs/max-ratio-one-pager.md`、
  `.agents/notes/implemented/bug-fix/2026-11-15-softmasked-reference-case.md`

- **Phase 2.2 `fqc-max-ref/v1` clip/indel CIGAR 编码**：在既有 per-read flags 上增加
  `EXTENDED` bit，支持 PAF `M/=/X/I/D` 与 `queryStart/queryEnd` 表达的左右 clip；I 存
  base code，D 不存序列，负链在 reverse-complement 后的 aligned query 上执行 CIGAR，
  纯全长 M 保持旧布局。`S/H/N/P`、空/零长度/超限操作、坐标消费量不一致仍回退 literal。
  合成 5 Mb 参考 + wgsim 3× 双端 150 bp：R1 17,423,235 B → **792,217 B
  （21.993× raw）**，mapped 49,998 / literal 2 / clipped 51 / indel 753；
  R2 → **796,633 B（21.871× raw）**，mapped 50,000 / literal 0 / clipped 44 /
  indel 745；R1 alignment 流 330,759 → 295,288 B，R2 330,199 → 299,286 B；
  `verify` 与解压 `cmp` 通过，R1 重复压缩逐字节一致。结构化 ID R1 由 331,553 B
  降到 **296,082 B（59.781× raw）**。旧 Phase 2 归档仍可 `verify`。**边界**：参考不计入；
  质量恒定 Q23；只支持 PAF CIGAR，不支持 S/H/N/P、长读 spliced alignment、BAM/CRAM、
  内置 mapper、跨 mate 质量/ID 联合或完整 30× paired run 验收；canonical LF 之外的字节保真仍未实现。
  → 详见 `docs/max-ratio-baselines/2026-11-15-ref-cigar.md`、
  `openspec/changes/archive/2026-11-15-max-ratio-phase2-cigar/design.md`、
  `.agents/notes/implemented/architecture/2026-11-15-max-ratio-phase2-cigar.md`

- **Phase 1 实验容器 `fqc-max/v1`（ratio-first 原型）**：新增独立 magic/全局头/块头/
  footer，以及 `max-compress`/`max-decompress`/`max-verify`（别名 `mc`/`mx`/`mv`）。
  ID 与 2-bit packed sequence 复用 v2 逻辑流，外层 zstd19；质量流按块在 htscodecs
  `v1.6.7` fqzcomp（策略 0/1 自适应）与 zstd19 之间取较小者；块级/全局 XXH64、临时
  文件 rename、截断/损坏/未知 magic 的 fail-closed 检查。真实数据：HiSeq 25k
  1,285,285 B（相对 v2 −21.36%，5.087× raw）；NovaSeq RNA-Seq 头部 12,280,644 B
  （−24.87%，8.165× raw）；WGS 头部 12,828,169 B（−23.69%，7.790× raw）；三个归档
  `max-verify` 与解压后 `cmp` 均通过。**边界**：只对 canonical LF FASTQ 逐字节还原；
  `+` 行内容/CRLF/空 read 未保真；`--max-ratio` 顶层开关、正式参考模式/伪基因组
  未实现；默认 CLI 与 `fqc-sequential/v2` 不变。→ 详见
  `docs/max-ratio-baselines/2026-11-15-max-container.md`、
  `openspec/changes/archive/2026-11-15-max-ratio-phase1-container/design.md`、
  `.agents/notes/implemented/architecture/2026-11-15-max-ratio-phase1-container.md`

- **Phase 2 参考压缩原型 `fqc-max-ref/v1`（开发工具）**：新增 `tools/ref_archive` /
  `fqc_ref_archive`，支持 FASTQ + external reference FASTA + PAF sidecar →
  `fqc-max-ref/v1`，以及 `decompress`/`verify`。mapped read 存 contig id、target
  offset、方向、mismatch delta/alt；未映射/非纯 `<len>M` read 回退 literal；quality
  每块在 fqzcomp（策略 0/1）与 zstd19 间取较小者；ID 在 Phase 2.1 后自适应
  raw/front，alignment 流 zstd19；块级 XXH64 + footer 滚动全局校验和；参考 contig
  表/摘要不匹配 fail closed；输出路径别名输入/参考拒绝。合成 5 Mb 随机参考 +
  wgsim 3× 双端 150 bp：R1 17,423,235 B →
  827,688 B（21.050× raw，mapped 49,194/literal 806），R2 → 827,546 B
  （21.054× raw，mapped 49,211/literal 789）；`verify` 与解压 `cmp` 通过，重复压缩
  SHA 一致。**边界**：参考不计入归档；质量恒定 Q23；PAF 只接受全长纯 M；无内置
  mapper/BAM、clip/indel、参考嵌入、SHA-256、跨 mate 联合或完整 30× paired run 验收；
  canonical LF 之外不保真。→ 详见
  `docs/max-ratio-baselines/2026-11-15-ref-container.md`、
  `openspec/changes/archive/2026-11-15-max-ratio-phase2-ref/design.md`、
  `.agents/notes/implemented/architecture/2026-11-15-max-ratio-phase2-ref.md`

- **Phase 2.1 自适应 ID front coding（`fqc-max-ref/v1` 扩展）**：block header 的
  `idCodec=2` 表示 front-coded ID 逻辑流，编码端每块同时尝试 raw 与 front-coded 的
  zstd19，取较小者；尾部 4 字节保存 front payload 未压缩长度，raw 时写 0 以保持旧归档
  逐字节兼容；block checksum 仍覆盖解码后的 raw ID 流。真实 WGS/NovaSeq 头部 ID 探针
  从 114,099/111,762 B 降到 1,085/1,105 B（约 −99%），随机 wgsim ID 自动回退 raw；
  人工结构化 ID 合成 R1 17,700,000 B → 331,553 B（53.385× raw，`front_id_blocks=2`），
  `verify` 与 `cmp` 通过。**边界**：53.385× 是合成机制验证，不是真实 30× WGS；参考
  不计入、质量恒定 Q23、无数字 token/delta 或跨 mate 联合 ID 编码。→ 详见
  `docs/max-ratio-baselines/2026-11-15-id-codec.md`、
  `openspec/changes/archive/2026-11-15-max-ratio-phase2-id-codec/design.md`、
  `.agents/notes/implemented/architecture/2026-11-15-max-ratio-phase2-id-codec.md`

- **vendored htscodecs fqzcomp 最小子集**：固定 `v1.6.7` tag/peeled commit/tarball
  SHA-256 与 BSD-3-Clause 许可证，仅包含 `fqzcomp_qual`、`utils` 及相关头；构建为私有
  静态库 `fqc_fqzcomp`，不安装、不暴露 C API。根 CMake 启用 C 语言与 `Threads`；
  Conan `exports_sources` 增加 `third_party/*`，避免打包漏掉 vendored 源码。→ 详见
  `third_party/htscodecs/README.md`

- **Phase 0 压缩比探针（开发工具）**：新增 `tools/ratio_probe` / `fqc_ratio_probe`，独立于
  生产 `FastqParser`，保留 `+` 行、CRLF/LF、空 read 与无最终换行，按
  `header/sequence/plus/quality/blank` 统计原始字节、质量分布、packed sequence 和
  gzip/zstd 基线；输出 `fqc-ratio-probe/v1` JSON。目标不安装、不进入主 CLI，不改变
  `fqc-sequential/v2` 或默认命令。新增 10 项 `ratio_probe_test`，覆盖空 read、CRLF、gzip
  输入、畸形输入和基线确定性。→ 详见 `tools/ratio_probe/README.md`、
  `docs/max-ratio-baselines/2026-11-15-hiseq.md`

- **Phase 1 质量 codec 探针（开发工具）**：新增 `tools/quality_probe` /
  `fqc_quality_probe`，用 htscodecs `v1.6.7` fqzcomp 与 zstd 对照 quality 流，输出
  `fqc-quality-probe/v1`，支持按块、策略 0–3、自适应 0/1 与 round-trip 校验。真实数据：
  HiSeq 全质量 558,189 B vs zstd19 678,308 B（−17.7%）；NovaSeq RNA-Seq 分箱
  质量头部 2,159,788 B vs 2,802,326 B（−22.9%）；WGS 分箱质量头部 2,168,649 B vs
  2,823,235 B（−23.2%）。按当前 FQC 归档估算，质量流替换可带来 15.5%–16.6% 总缩减
  （未计入新容器开销；容器实测见上一条 `fqc-max/v1`）。目标不安装、不进入主 CLI，不改变
  `fqc-sequential/v2` 或默认命令。→ 详见 `tools/quality_probe/README.md`、
  `docs/max-ratio-baselines/2026-11-15-quality-codecs.md`

### 改进

- **归档字节缓冲不再整块零初始化**：`fqc::ByteBuffer`
  （`std::vector<uint8_t, NoInitAllocator<uint8_t>>`）取代裸
  `std::vector<std::uint8_t>`，用于 `RawFrame` / `DecodedBuffer` /
  `CompressedFrame` 的载荷与 `CompressedStream` 的解压输出缓冲。这些缓冲
  `resize(n)` 之后立刻被 `readExact` / `ZSTD_decompress` 整块覆盖，
  `vector::resize` 的值初始化（整块 memset）纯属浪费；实测约 8 ms/GiB
  （64 KiB 块）～30 ms/GiB（4 MiB 块）。分配器只把无参构造变成空操作，带参构造
  仍是真实构造，`assign`/`insert`/`push_back`/`resize(n, v)` 语义不变。
  **兼容性**：`RawFrame`/`CompressedFrame` 字段类型由
  `std::vector<std::uint8_t>` 变为 `ByteBuffer`，绑定到 `std::vector<uint8_t>&`
  的外部代码需同步改型；`.data()`/`.size()` 等用法不受影响。归档格式不变。

- **解码管线预算构造收口**：`decompress` 与 `verify` 共用
  `makeDecompressPipeline`，解码 worker 数归一、同存帧预算和逐帧上限只推导一次；
  行为不变。

- **FASTQ 行读取错误收敛**：`FastqParser` 新增 `readLineChecked`，把
  "超长行 / 底层流错误 / 干净 EOF" 的重复分支收敛为一个 `Result<bool>` 契约；
  `readRecord` 与 `readRequiredLine` 只保留各自的 EOF 语义。错误文本统一带行号，
  解析行为不变。

- **帧提交与遥测快照收口**：`pushWithCredit` 统一"取 credit -> push -> push
  失败归还"的 source 逻辑（含并行解析的 owner 变体）；`makeTelemetry` 统一三条
  流水线的 timings / queue stats / in-flight 高水位快照。新增 4 个 limiter 单测
  覆盖取消、普通/owner 失败归还与成功路径。行为、帧顺序与归档字节不变 → 详见
  `.agents/notes/implemented/architecture/2026-11-06-frame-submit-and-telemetry.md`

- **realistic 基准刷新**：用聚合内存预算修复后的 `513b9f9` 重跑 512/1024 MiB
  realistic 基准，归档到 `perf-baselines/2026-11-06-realistic-64mib/`；README 性能表
  与 `docs/benchmarks.md` 改为当前绝对 baseline。旧 2026-11-05 归档保留为历史，
  不同运行窗口不可横比，尤其不能把数字差异归因于代码。

- **流水线结果与遥测统一**：`CompressPipeline` / `ParallelParsePipeline` /
  `DecompressPipeline` 共用 `PipelineRunStats`（canonical `ArchiveStats` + 阶段计时 +
  队列快照 + in-flight 高水位 + `logicalBytes`），删除命令层的 `toArchiveStats` 翻译；
  `decompress` / `verify` 也输出与压缩对称的分段计时。压缩 `run` 成功时负责写 footer
  并 flush，使 `archive.encodedBytes` 是完整归档快照。归档字节布局不变 → 详见
  `.agents/notes/implemented/architecture/2026-11-06-unified-pipeline-results-and-telemetry.md`

- **共享 worker stage**：三条流水线的 `pop -> handler -> push` 循环、首个错误记录、取消请求、
  异常屏障和 worker 本地计时合并收敛到 `pipeline::startWorkerStage`，删除约 130 行重复控制流。
  helper 不接管队列关闭、线程 join 顺序或 reader/writer 生命周期，也不引入通用 DAG；
  输入/输出队列容量独立推导，并新增直接契约测试（成功、错误、异常、stop、计时）。
  归档格式与帧顺序不变，单帧与 8 帧归档均通过改动前后逐字节 `cmp` → 详见
  `.agents/notes/implemented/architecture/2026-11-06-shared-worker-stage.md`

- **共享异常屏障**：reader / writer / parser 线程的 6 处 `try/catch` 收敛到
  `pipeline::runGuarded` / `recordGuardedError`，统一“首个错误 + request_stop”；
  worker stage 的异常路径复用同一实现。原 reader/writer 的 catch 会覆盖循环内已记录的
  具体错误，现在每个错误槽只保留首个失败；归档格式不变。

- **全流水线唯一首个错误槽**：压缩、并行解析和解压三条流水线不再各自维护
  `readerError` / `encoderError` / `writerError` 并按固定阶段优先级返回，而是共享一个
  `firstError`。所有阶段只在错误路径上通过同一把锁写入，先失败者保留，后续级联失败不
  覆盖根因；正常路径无锁。三条流水线共删除 6 个错误槽和 3 组优先级分支，归档格式与
  成功路径行为不变。→ 详见
  `.agents/notes/implemented/simplification/2026-11-06-single-pipeline-error-slot.md`

- **遥测字段语义化**：`queue1Stats` / `queue2Stats` 改为 `inputQueueStats` /
  `outputQueueStats`，`workerWorkNs` 改为 `workerPrimaryNs`；日志同步使用
  input/output，避免读者记住队列方向。归档格式不变。

- **ARM64（AArch64）构建适配**：Release 的 native 调优在 aarch64 改用
  `-mcpu=native`（clang 的 `-march=native` 在 ARM 上只映射到 `generic`）；新增
  `conan/profiles/clang-armv8` 与构建文档；decompress/verify 新增
  `--decode-workers`（0 = 默认 4），便于多核 ARM 独立调节解码并行度 → 详见
  `.agents/notes/implemented/architecture/2026-10-27-arm64-adaptation.md`

- **2-bit 打包热循环优化**：改为 256 字节查表 + 每 4 碱基无分支展开，避免 clang
  在 ARM 上因 switch 无法向量化。1 GiB illumina、`--parse-workers 12` 从约
  331 提升到约 419 MiB/s（同机 A/B，+27%）；归档格式与压缩比不变。

- **parser 行缓冲复用**：`FastqParser` 复用 header/`+` 行的临时 `std::string` 容量，
  减少每条记录两次短命分配；parser 由单线程独占，无需加锁。
- **realistic benchmark 默认**：`FQC_PERF_DATA` 默认从 `structured` 改为 `realistic`
  （Illumina-like 位置相关质量、ONT-like 宽质量分布）；`structured`/`random` 保留为
  压力 fixture。旧 `2026-08-30` baseline 已标注为 structured 压力数据，
  1051×/1204×/11419× 压缩比不能与真实语料横比。新增 512/1024 MiB realistic
  正式 baseline（`perf-baselines/2026-11-05-realistic/`），含原始 JSONL、极差与 RSS。
- **benchmark 工具修正**：realistic Illumina header 改为标准 7 段，header 字节估算按
  短/长读区分；未知 `FQC_PERF_DATA` 显式报错；小尺寸 JSON 数字补前导零、计时下限
  0.01s 避免除零；`bench.sh` 归档说明不再覆盖手工内容，并记录 CPU 型号、编译器版本
  与源码 dirty 标记。
- **标准流关闭 C stdio 同步**：CLI 启动时 `std::ios::sync_with_stdio(false)`，
  减少 stdin/stdout 路径上的逐字符锁；`std::ofstream` 不受影响，日志仍走 stderr。

- 并行解析的 parser 扇出与 encoder 池解耦：encoder 数量采用 `min(K, 4)`，避免提高
  `--parse-workers` 时机械地成倍创建 CPU 编码线程 → 详见
  `docs/postmortems/2026-09-21-worker-topology.md`

### 修复

- **`scripts/test.sh` 零匹配过滤器静默全绿**：GTest 对零匹配的
  `--gtest_filter` 返回成功，pattern 拼错时整轮测试一条用例都没跑却是绿的。
  脚本现在先用各 `*_test` 的 `--gtest_list_tests` 确认过滤器至少命中一条用例，
  否则以退出码 1 报错并提示检查拼写。

- **超长 FASTQ 行在分配后才发现**：`FastqParser` 原先用 `std::getline(string)`
  读完整行再检查长度，gzip 解压出的恶意超长行可绕过 `--memory-limit` 打满内存。
  改为 64 KiB 固定缓冲分块扫描，超过上限立即排空并返回格式错误；新增跨块边界
  的拒绝/接受回归。分块实现同时修正 EOF 判定：`getline` 读到 EOF 但已取到字符时
  只置 eofbit、不置 failbit，原实现把它当成分隔符会吃掉最后一行的末字符，导致
  无尾随换行的合法记录被截断。
- **解码帧内存预检漏计记录字符串与序列 4:1 展开**：`estimateDecompressionPeak`
  只累计原始流与压缩流，未计 `decodeRawStreams` 复制进 `ReadRecord` 的 id/quality
  以及 2-bit 序列解码后的约 4 倍字符串；伪造帧可让 `readRawFrame` 的预检通过后
  实际分配数倍内存。估算现在在 raw 流之外再计入解码副本
  `rawIds + 4 × rawSequences + rawQualities`；`HigherQualityLevel...` 回归的
  测试预算随真实峰值调整为 8 MiB。
- **fuzz harness 的 8 MiB 预算永远无法解析归档**：`memoryLimitBytes` 必须大于
  `kCodecMemoryReserveBytes`（16 MiB），否则所有帧在预算检查处被拒；改为
  `16 MiB + 8 MiB`。
- **Release workflow 权限过大**：workflow 级 `contents: write` 改为 `read`，
  只有 release job 持有写权限。

- **Release 工作流取件路径与构建 preset 不一致**：`.github/workflows/release.yml` 用
  `clang-release-portable` 构建，却仍从 `build/clang-release` 取二进制，打 `v*` tag 时
  sanity 与产物暂存必然失败。改为由 job 级 `PRESET` 变量推导构建目录与产物路径；
  发布资产同时附带 `LICENSE` 与静态链接依赖的许可证声明 `THIRD_PARTY_NOTICES.md`。

- **并行对齐不再把块边界处的 `'@'` 质量行误判为畸形记录头**：块边界正好落在上一
  记录以 `@` 开头（Phred+33 Q31）的质量行首或其前导 `\n` 时，对齐扫描的
  `partialFirstChar` 为空，合法数据被当畸形头返回，worker 的 parser 报
  `invalid FASTQ at line 3: expected '+'`；对称地，边界落在 header 行内部时残段
  可行性把已判定为质量行的 `@I` 行剔除，使合法的 `[seq, '+', qual]` 残段退化成
  `[seq, '+']`，报 `no valid FASTQ record starts`。修复：用窗口首行前的字节几何
  （裸 `+` 行，兼容 CRLF）补全 `p==0` 的质量行判定；残段可行性改为计入物理存在
  的 skipped 行。新增 2 个单测 + 2 个集成回归（70 B/K=3、78 B/K=4 精确命中两种
  几何）。→ 详见
  `.agents/notes/implemented/bug-fix/2026-11-08-parallel-alignment-at-quality-boundary.md`
- **非裸 `+` 行不再被静默改写**：`FastqParser` 此前接受 `+id` / `+desc` 等带内容的
  `+` 行，但归档只保存 ID/sequence/quality，解压固定输出裸 `+`，合法 LF-only
  输入的往返结果被静默改写。现在带内容的 `+` 行返回 `kFormatError`，错误文本说明
  归档不保存该字段；README / ALGORITHM 的无损边界同步列出该限制。新增
  `FastqParserTest.RejectsNonBarePlusLine`。→ 详见
  `.agents/notes/implemented/bug-fix/2026-11-08-non-bare-plus-line.md`
- **低内存预算下的聚合峰值超限（64 MiB 不是硬上限）**：`--memory-limit 64` 下实测
  顺序压缩 / 4 parser / 8 parser / 解压峰值 RSS 为 71.8 / 133.5 / 200.5 / 92.5 MiB。
  根因有三处：16 MiB 编解码器/运行时预留被逐帧重复计入；单帧峰值检查用的是整机预算，
  没有按最大同存帧数分摊；采样只按碱基限流且在整个流水线期间常驻。修复：峰值估算改为
  帧本地（全局预留只计一次）；逐帧预算按
  `2×(队列深度-1) + in-flight worker 数 + 源端本地帧数` 分摊。并行解析的预算窗口
  取 `max(K,4)`：K>=4 为 `6+2K`，与 `InFlightLimiter` 实际容量一致；K=1 与顺序路径
  同预算，保证 `--parse-workers 0/1` 在低内存下归档逐字节一致；K=2/3 略保守。采样
  按实际持有字节限流，并采用“先加入、后停止”避免消费后丢弃。默认 16 GiB、默认
  并行度下目标帧与归档逐字节不变；64 MiB 下实测顺序约 18.5 MiB、K=4 约 25.8 MiB、
  K=8 约 27–28 MiB、解压（顺序归档）约 21 MiB，round-trip 与 verify 通过。新增
  `SequentialAndSingleParserFrameIdenticallyAt64MiB` 回归测试。**兼容性边界**：归档
  帧大小与压缩预算相关，解码预算需覆盖帧峰值；新版 16 GiB 归档在 64 MiB 下会被拒，
  旧版 64 MiB 归档在新版下约需 101 MiB（128 MiB 实测 round-trip 通过）。格式不变，
  提高 `--memory-limit` 即可读取。→ 详见
  `.agents/notes/implemented/bug-fix/2026-11-06-aggregate-memory-budget.md`

- **输出路径探测不再抛异常**：`validateOutput` 改用
  `std::filesystem::exists(path, error_code)`；权限不足等文件系统错误现在返回
  `kIOError`（退出码 2），不再落入 unexpected error（退出码 3）。

- **头部尾随空格静默丢失（无损硬约束违背）**：`@id `（恰一个尾随空格）往返时丢字节。
  根因：`FastqParser` 按首个空格把头部切成 id/comment 时丢弃了分隔空格本身，comment 为空时
  重建无法区分"有分隔、空 comment"与"无 comment"。修复：comment 语义改为**从首个分隔空格起
  （含该空格）的整段文本**，重建时 `id + comment` 原样拼接，任意头部都能逐字节往返。
  **注意（向后兼容）**：这是 v2 归档 ids 流 comment 字段的语义变更——旧归档（comment 不含前导
  空格）在新二进制解压时 comment 会少一个空格（`id x` 变 `idx`）；仓库内冻结 fixture 均为无
  comment 记录，不受影响。`canonicalFastqBytes` 同步去除伪造分隔符的 +1。

- **并行解析块边界对齐误匹配 `'@'` → 幻影记录注入（静默数据损坏）**：块边界落在头部行中段且
  该处恰为 `'@'` 时，`findFirstRecordStart` 会把行尾残段误判为记录起点，注入一条截断头部的幻影
  记录；归档校验和自洽，`verify`/解压全部通过。修复：候选命中必须处于**真正的行首**（前一字节
  为 `\n` 或文件起始），残段直接跳过。质量行以 `'@'` 起始（Q31）仍安全，不受影响。

- **`trimTrailingCr` 剥离所有尾随 `\r`**：改为只剥离与 `\r\n` 成对的单个 CRLF 行尾 `\r`；数据中
  真实存在的尾随 `\r`（如 `SEQ\r\n\r\n`）保留一个，encode 阶段以"无效逻辑记录"响亮拒绝而非静默
  篡改（fail-closed）。

- **归档读取把底层 I/O 错误伪装成格式错误**：`readExact` 在 `badbit`（如损坏的 gzip 成员）时
  返回 `kFormatError` "truncated"，误导排障。改为 `badbit → kIOError`。

- **空文件 + `.gz` 扩展名被误判为 gzip**：0 字节输入按扩展名回退到 gzip 路径报
  "truncated gzip" 误导性错误。改为 0 字节即视为空普通输入（干净 EOF）。

- **MPMC post-close push 足枪**：`close()` 后 `push()` 不再成功入队，而是立即返回 `false`
  （此前会静默接受条目，可能滞留于消费者已退出、无人再取的队列）。

- **ChunkOrderer 重复键静默丢帧**：`submitFrame` 遇重复 `(chunk, local)` 键时输出告警日志
  （原 `emplace` 静默丢弃）。

- **reorder 等待区不受队列深度约束**：writer 从有界队列取出乱序帧后，`ReorderBuffer`/
  `ChunkOrderer` 的 pending map 仍可能持续增长，原先“队列深度 + worker 数”不是实际在途上界。
  新增跨阶段 in-flight credit 窗口，覆盖队列、worker 和保序等待区；并行解析为每个 chunk 保留一个
  专属 credit，避免后续 chunk 抢占全部窗口导致前置 chunk 环形等待。→ 详见
  [docs/postmortems/2026-09-21-inflight-reorder-window.md](docs/postmortems/2026-09-21-inflight-reorder-window.md)

### 构建

- **actions/cache 升级到 `v6.1.0`**：共享 `conan-build` composite action 从
  `v4`（Node 20）升级到 `v6.1.0`（Node 24），消除 GitHub Actions 的 Node 20
  弃用告警；缓存 key、`restore-keys` 和 Conan 目录语义不变。

- **Release 发布门禁**：`v*` tag 先校验 tag 格式、`VERSION` 与 CHANGELOG 同名非空版本段，
  再构建并跑 round-trip + verify sanity；成功后只创建或更新 draft Release，由维护者
  核对产物后手动发布。workflow 会拒绝修改已正式发布的 Release，避免重跑 tag 覆盖
  已有发布。→ 详见 `.agents/notes/implemented/process/2026-11-17-release-draft-gate.md`

- **CI clang-tidy/sanitizer 门禁恢复**：clang-tidy 的“只配置”路径关闭 C++ 模块扫描，
  避免 `@...o.modmap` 不存在；max-ratio 新代码的魔数、const、optional 解引用和
  fqzcomp `malloc` 缓冲区按仓库规则收敛；CI ASan 仅关闭 GTest 1.17.0 + libc++18
  静态注册路径的 container-overflow 误报，本地 clang-21 ASan 仍开启该检查。→ 详见
  `.agents/notes/implemented/process/2026-11-15-ci-module-scan-and-gtest-asan-false-positive.md`

- **Release workflow 的第三方 Action 固定到 commit SHA**：`checkout`、
  `ccache-action`、`action-gh-release` 由可移动 tag 改为 40 位 SHA（保留
  版本注释），避免 tag 被重指后以 `contents: write` 权限执行未审计代码；
  版本更新仍由现有 Dependabot 的 github-actions 规则提 PR。

- **fuzz 预设与 libc++ 混链的误导性链接错误**：libFuzzer 预编译运行时按
  libstdc++ 构建，与默认 `clang-base` 的 `-stdlib=libc++` 混链会报
  `std::__cxx11::basic_string...` 未定义符号。`tests/CMakeLists.txt` 在
  `FQC_BUILD_FUZZERS` 分支增加配置期守卫，检测到 libc++ 时直接给出正确的
  `conan install -s compiler.libcxx=libstdc++11` 与构建命令。
  使用 libstdc++ 的 Conan 工具链已在本机实跑两个 harness（40 秒 + 修复后
  25 秒两轮，无崩溃），步骤记入
  `.agents/notes/implemented/process/2026-11-08-fuzzer-libstdcxx-toolchain.md`。
- **CI job 超时上界**：`ci.yml`、`fuzz-nightly.yml`、`pages.yml` 与 `release.yml`
  的所有 job 增加 `timeout-minutes`（10–30 分钟，按任务耗时分层），避免 runner
  挂起或依赖卡死时长时间占用 Actions 额度；触发条件与发布门禁不变。

### 文档

- **文档引用去行号化**：`docs/fastq-compression-survey.md` 与 `docs/roadmap.md` 中的
  `文件:行号` 引用全部改为 `文件#节标题`（引代码改指符号名），被引文档增删行不再导致
  引用漂移；约定记入 AGENTS.md「注释与文档语言」。
- **max-ratio 数据集 manifest**：新增 `docs/max-ratio-baselines/datasets.md` 与
  `datasets.json`，固定 HiSeq 25k 全质量样本、NovaSeq `DRR174812` R1 头部 21,110,784 B
  子集（303,610 reads，RNA-Seq 分箱质量）和深覆盖 WGS `SRR14724532` 头部 21,110,784 B
  子集（298,974 reads，WGS 分箱质量）/完整 35× run manifest 的 accession、ENA MD5、
  本地 SHA/字节数与口径边界；WGS 完整 run 未下载。
- **压缩比专项调研与最高压缩比方案**：新增 `docs/max-ratio-design.md`、ADR-0003、提案笔记
  与 `openspec/changes/archive/2026-11-14-max-ratio-phase0-benchmark/`。记录 2025–2026 年
  ORA/Genozip/SPRING/PgRC2/Mstcom/FQSqueezer/fqxv/FastqCA 等方案的压缩比、代价与可比性
  边界；补充真实 HiSeq 小样本的流级实验、合成数据反例、许可证边界与结论→来源矩阵。
  明确实现顺序为 Phase 0 测量底座 → Phase 1 质量/ID/metadata → Phase 2 有参
  `max-ref`（绝对压缩比优先）→ Phase 3 无参 `max-ref-free` → Phase 4 速度/内存。
  当前 `fqc-sequential/v2` fast 模式与默认 CLI 行为不变；Phase 0 探针/数据集 manifest、
  Phase 1 质量 codec 探针/实验容器 `fqc-max/v1`、Phase 2 PAF 参考原型
  `fqc-max-ref/v1` 与 paired 小切片已实现；Phase 3 与最终格式未实现，Phase 2 完整
  30× WGS 与完整 paired run 仍未验收（R1/R2 头部 paired 小切片见顶部条目）。
  → 详见 `docs/max-ratio-design.md`、`docs/decisions/0003-max-ratio-mode.md`、
  `docs/max-ratio-baselines/2026-11-15-quality-codecs.md`、
  `docs/max-ratio-baselines/2026-11-15-max-container.md`、
  `docs/max-ratio-baselines/2026-11-15-ref-container.md`、
  `openspec/changes/archive/2026-11-14-max-ratio-phase0-benchmark/proposal.md`、
  `openspec/changes/archive/2026-11-15-max-ratio-phase1-container/proposal.md`、
  `openspec/changes/archive/2026-11-15-max-ratio-phase2-ref/proposal.md`

## [0.1.0] - 2026-08-21

### 新增

- **跨族 magic 识别**：打开归档时先做 8-byte magic 分派；遇到 Rust `fqc-indexed/v2`（`89 46 51 43 0D 0A 1A 0A`）返回明确的 unsupported format family 错误并指向 `holtwood-genomics/fq-compressor-rust`；未知 magic 与截断 magic 分开报错（`verify`/`decompress` 均覆盖，不创建输出）。
- **fqc-sequential/v2 格式规范**：建立仓库内 `openspec/` 格式契约，记录 magic、版本、header/frame/footer 结构、checksum 覆盖和 rejection 行为。添加格式契约测试 (`tests/format/format_contract_test.cpp`)、冻结 SE/PE 归档 fixture (`tests/fixtures/sequential-v2/`，含生成 commit、命令与 SHA-256 manifest) 及解码兼容测试 (`tests/format/frozen_fixture_test.cpp`，逐记录比对冻结归档与 FASTQ 期望)。标注该实现为 `fqc-sequential/v2` 格式族（与 Rust `fqc-indexed/v2` 通过 magic 区分）。
- **并行解析（路线图阶段 H，压缩吞吐 +47.7%）**：未压缩普通文件输入时，解析从单线程串行升级为数据并行——K 个 parser worker 各自打开独立 ifstream，按字节块切分 `[sampleEnd, fileSize)`，经边界对齐协议解析各自块内起始的记录，帧按 `(chunkId, localId)` 两级标记，由新组件 `ChunkOrderer` 在 writer 端按字典序重组（`ReorderBuffer` 的两级推广）；encoder/writer 段与顺序路径同源。`compress --parse-workers N`（默认 4，0 = 强制顺序）。
  - **边界对齐协议**：候选行首 `@` + 结构回验（`+` 行、seq 长度==qual 长度，与 `FastqParser` 的结构性接受规则完全镜像；内容校验统一留给 `encodeFrame`），失败回退一行续扫——质量行以 `@` 起始（Q31）不会误判（含对抗 fixture 测试）。
  - **采样连续性**：profile 采样保持在主线程，采样记录作为 worker 0 的累积器种子（不是独立块），`FastqParser` 新增 `bytesConsumed()` 精确记录采样终点偏移。
  - **退化纪律**：gzip/stdin/双端输入自动走原顺序路径（gzip 流式不可随机切块、stdin 不可寻址、双端锁步复杂度爆炸）；`--parse-workers 1` 的并行机器用于分帧一致性门禁。
  - 分派探测复用 `io::detectCompressionFormat`（magic 嗅探），新增 `--parse-workers` CLI（0–64）。
  - 实测（A/B 同窗口，64 MiB random ×5）：illumina 压缩 **+47.7%**（100.75 → 148.84 MiB/s，spread 区间不重叠，reader 并行 4 路直击 Amdahl 确认的瓶颈）；ont -1.3%（长读解析占比小，噪声内）；解压路径未动。压缩比代价 2.9588 → 2.9572（块尾关帧的切分开销）。
- **质量流 per-stream zstd level（路线图阶段 I 番外）**：`compress --quality-level N`（1–19）允许质量流单独提升 zstd 档位，ID/序列流保持 level 1。zstd 帧自描述，解码零改动、codec ID 不变、线上格式零破坏；默认 level=1 与阶段 F 归档逐字节一致。
  - **CODEC_GATES 准入门槛判定**（吞吐回退 ≤10% 且压缩比改善 ≥3% 才合入默认值）：拟真质量分布（64 MiB，Q38–41 集中）下 L7/L9 体积 −3.3%/−4.0% 但压缩吞吐 −43%/−53%，L19 体积 −10.6% 但吞吐 −97%；11 符号随机质量下 L3–L9 归档反而更大（+3–7%）。**无任何档位通过门槛 → 默认保持 level 1**，选项仅作为 CLI 实验入口保留。实测曲线见 `docs/fastq-compression-survey.md` §6。
  - 单测：高层级只影响质量流载荷（ID/序列载荷跨层级逐字节一致）、越界 level 拒绝（kUsageError）、高层级归档 round-trip 一致。
- **流水线可观测性（路线图阶段 E）**：
  - `MpmcQueue` 新增 relaxed 原子计数器（push/pop 次数、满/空阻塞次数、高水位），独占缓存行隔离计数流量与同步状态；`stats()` 返回快照。
  - `PipelineStats` 新增 `StageTimings`（reader parse/push、encoder pop/encode/push、writer pop/zstd+io、wall）与两条队列的计数器快照；worker 本地累计、退出时单次 relaxed 合并，时钟采样不进同步热路径。
  - `compress` 非 quiet 模式输出两行分段计时与队列统计（`-q` 抑制）。
- **benchmark 平台加固（`tests/e2e/test_performance.sh`）**：warmup 轮（`FQC_PERF_WARMUP`）；`FQC_PERF_REPEATS` 默认 3→5；median 之外新增 [min..max] 极差报告并写入 jsonl（附 git commit 与运行配置头）；A/B 模式（`FQC_PERF_BIN_B`）在迭代内交错跑两个二进制、各自独立 round-trip 校验、SLA 只约束被测二进制 A；`FQC_PERF_ARCHIVE=<slug>` 归档到 `perf-baselines/YYYY-MM-DD-<slug>/`。
- **计时源改单调时钟**：`date +%s.%N`（CLOCK_REALTIME）在 WSL2 主机对时回跳时会产生负时长样本——median 静默吸收所以旧脚本从未暴露，极差报告一上线就抓到；改用 `/proc/uptime`（CLOCK_BOOTTIME）从机制上杜绝负样本。

### 变更

- **clean code 收口**：`AGENTS.md` / CLI 描述与当前 MPMC 流水线对齐；`FQC_TRY` 降低 `Result` 传播样板；profile 检测独立为 `profile.cpp`；去掉无语义的 `FastqRecord` 别名；生产注释去掉课程阶段叙事，只留不变量。
- **ENA 转写长读可 auto 识别为 ONT**：`detectProfile` 在 Illumina 长度规则之后，把多数 ID 为 `SRR`/`ERR`/`DRR` + 数字的长读判为 `ont`（档案生成 FASTQ 会丢掉 `runid=`）。短读 ENA 头仍按长度走 Illumina；无 accession 的模糊长读继续拒绝。单测覆盖 `ERR` 前缀，以及 `/ccs` 优先于 `SRR` accession。
- **CI 新增 ASan+UBSan 门禁**：`sanitizer` job 与 build-and-test 并行，用 `clang-asan` preset 构建并跑全部测试；GTest 以 `--build=gtest*` 强制与项目同工具链从源码构建，避免预编译包混链误报；LeakSanitizer 因 ptrace 环境限制保持禁用（发布机检查项），`alloc_dealloc_mismatch` 因系统 libc++18 未插桩的异常释放误报而关闭（其余 ASan/UBSan 检查保持）。
- **文档：修正 `verify` 语义**：README/ARCHITECTURE 不再声称“不解压即可完整校验”；明确
  `verify` 完整解码并校验但不写 FASTQ，成本与 decompress 同量级；XXH64 为完整性检测而非密码学认证。
- **分帧核算从 capacity 口径改为 size 口径**：`FrameAccumulator::retainedBytes` 改用字符串 size 而非 capacity——libc++ `getline` 的字符串 capacity 取决于行相对 streambuf 缓冲相位的位置（跨界行 capacity 更大），capacity 口径使帧边界依赖于流的缓冲相位，跨路径（顺序 vs 并行）分帧不可复现。size 口径下分帧是纯内容函数，`--parse-workers 0` 与 `--parse-workers 1` 归档逐字节一致。保守性不变：内存预检 `estimateCompressionPeak` 仍按 capacity 核算；线上格式不变、旧归档完全可读。新归档与旧二进制不再逐字节一致（分帧规则变化，非格式变化）。→ 详见 [docs/postmortems/2026-07-28-getline-capacity-framing.md](docs/postmortems/2026-07-28-getline-capacity-framing.md)
- 共享 `FrameAccumulator` 组件：顺序 reader 与并行 parser worker 的分帧规则单一来源（防漂移）。
- **解压路径流水线化 + 泛型 RecordSink（路线图阶段 G）**：解压从纯顺序循环升级为与压缩路径镜像的三段流水线，zstd+decode 不再与 FASTQ 写盘串行。
  - format 层拆分：`ArchiveReader::readFrame` 拆为 `readRawFrame`（I/O + 全部边界/内存预检，footer 结构解析后暂存）与 free `decodeRawFrame`（zstd 解压 + 逻辑校验和验证 + 记录解码，纯计算、worker 线程安全）；`readFrame` 保留为组合 API 且行为不变（archive_test 全部原样通过）；新增 `RawFrame`/`DecodedFrame`/`ArchiveFooter` 类型与 `footer()` 访问器；`advanceGlobalChecksum` 提升为公开函数（顺序依赖，调用方必须按帧序应用）。
  - 新 `DecompressPipeline`（reader → decoder×N → writer(reorder 按序提交)）：**滚动全局校验和严格留在 writer 有序端**（链式顺序依赖，本阶段头号正确性陷阱）；footer 校验（totals + 全局校验和）在 join 后由 writer 侧有序累积值对比，严格性与顺序版一致；内存预检在 `readRawFrame` 内完成后再入队，在途包络 = 2×4+N 与压缩路径同型。
  - 泛型 stage 落地为 `RecordSink`（`std::function<VoidResult(std::vector<ReadRecord>)>`：逐帧严格按帧序、writer 线程调用、失败经 stop_source 级联取消）：decompress sink = 写 FASTQ，verify sink = 仅计数——同一流水线的第一个复用者。worker 循环保持手写，未造 pipeline 框架（"最小核"纪律）。
  - 验证：新旧二进制解压同一归档输出**逐字节一致**（滚动校验和尾值一致的最强形式）；篡改 footer 全局校验和 → kChecksumError、篡改 footer totals → kFormatError、载荷字节翻转不可静默通过、截断归档报错、sink 失败取消无死锁、空归档正常；e2e round-trip cmp 通过（16 GiB / 64 MiB 两档）；clang-debug / clang-tsan 10/10。
  - 性能：A/B 同窗口解压 +4.2%/+2.0%（spread 重叠、噪声内——64 MiB 输入仅 ~2 帧限制重叠收益，多帧/大输入场景才有明显收益）；解压 maxRSS +21–42%（~134 MiB，顺序版持有 1 个解码帧 → 流水线在途多帧的预期代价，远低于 16 GiB 预算）。
- **zstd 下沉到 encoder worker（路线图阶段 F）**：压缩流水线的 CPU 密集段全部迁入 worker 池，writer 退化为纯 I/O。
  - format 层：新增 `CompressedFrame`（三路压缩后字节 + 帧头所需的 raw 尺寸 + 逻辑校验和）与 free 函数 `compressFrame`（纯计算、worker 线程安全；逐流压缩并立即释放对应 raw 流，常驻峰值保持 raw×3 + 单份 `ZSTD_compressBound` scratch）；`ArchiveWriter::writeEncodedFrame` 由 `writeCompressedFrame` 取代（只拼装帧头 + 写盘 + 更新校验和，不再做任何 CPU 密集工作）；`writeFrame` 重组为 encode → compress → write 三步，线上格式与 codec ID 完全不变。
  - pipeline 层：queue2 载荷从 raw 流改为压缩后流（在途占用只降不升）；分段计时新增 `encoderCompressNs`，`writerCompressNs` 更名 `writerWriteNs`，观测日志措辞同步（encoder `zstd=` / writer `write=`）。
  - 内存口径：`estimateCompressionPeak` 每帧已含 raw + compressBound，N 个 worker 并发持有 bound scratch 仍被在途 12 帧上界覆盖；实测 64 MiB 输入 maxRSS 上升 10–18%（bound scratch 从 writer×1 变为 worker×N），峰值 ~216 MiB 仍远低于 16 GiB 预算。
  - 验证：**归档逐字节一致**——基线（阶段E）与阶段F 二进制同输入 .fqc 完全相等（illumina/ont × 16 GiB/64 MiB 两档内存限制，cmp 零差异），依据是同版本同参数 `ZSTD_compress` 输出确定 + reorder 保序 + 帧 id 由 writer 计数器派生；writer 段从 zstd+io 占 wall ~20% 降为 write ~5%（趋近纯 I/O）；A/B 同窗口吞吐 delta 在环境噪声内；clang-tsan 9/9 无竞争。
- **接入并发主路径**：`ArchiveEngine::compress` 改用 `CompressPipeline`（reader/writer 双线程 + 有界 SPSC 队列）替代串行 `FrameAccumulator`，压缩流水线真正并发生效。此前 `CompressPipeline` 已存在但无任何调用点。
- `CompressPipeline::run` 扩展支持样本注入（`initialRecords`）、双端输入（`mate`）、逻辑字节统计（`logicalBytes`）。

### 修复

- **并行边界对齐不再静默丢弃畸形记录（数据丢失）**：对齐扫描原以"纯 IUPAC"做候选预检，比 `FastqParser` 更严——畸形记录（非 IUPAC 序列等）的 header 若落在非首 chunk 的对齐区会被拒为候选、对齐跳到下一条记录，导致该记录无人解析，产出缺记录的合法归档（顺序路径对同一输入响亮报错）。修复：候选检查只镜像解析器的结构性规则（`+` 行、长度相等），内容校验统一由 `encodeFrame` 承担；被 EOF 截断在 body 中的候选同样返回其偏移，让 parser 报出与顺序路径一致的错误。残留保守边界：`@` 行后紧跟 EOF/单个空行的情形维持 nullopt（无法与合法文件末尾以 `@` 起始的质量行区分，宁可漏报畸形也不误伤合法输入）。→ 详见 [docs/postmortems/2026-08-04-parallel-alignment-silent-skip.md](docs/postmortems/2026-08-04-parallel-alignment-silent-skip.md)
- **gzip 输入底层 I/O 错误不再静默截断**：`GzipStreamBuf` 在底层流读失败（badbit）时原先以 EOF 收尾，解析器会把截断当正常结束；现在 decompress 无产出且未到 gzip 结尾时抛错，流经 istream badbit 由解析器上报 `kIOError`。
- 并行 worker 每个文件只开一个 ifstream（对齐与解析复用同一流），并补齐 parse 段 `seekg` 失败检查。
- `CompressPipeline` reader 对 `span<const ReadRecord>` 元素的误导性 `std::move`（实际触发拷贝）改为显式拷贝。
- **并发流水线死锁**：`SpscQueue` 新增 `abort()` 机制，writer 写入失败时中止队列，解除 reader 在满队列 `push` 上的自旋阻塞。此前 writer 失败后 reader 会永久卡在 `push`，导致 `reader.join()` 挂死。
- **双向唤醒对称性**：`push` 返回 `bool` 并在自旋时检查中止标志，`pop` 在空队列时检查中止与关闭，与 `close()` 形成完整的双向唤醒。
- **SPSC `pop()` 丢失尾帧竞态**：`head_` 与 `closed_` 是独立 atomic，`pop` 先读 `head_` 再读 `closed_` 时，消费者可能看到 stale `head_` 却看到 `closed_=true`，误判队列空而返回 `nullopt`，丢失 `close` 前最后一次 `pushFrame` 的帧。修复为观察到 `closed_/aborted_` 后再 acquire 重读 `head_` 做终检。→ 详见 [docs/postmortems/2026-07-24-spsc-pop-lost-tail-frame.md](docs/postmortems/2026-07-24-spsc-pop-lost-tail-frame.md)

### 删除

- `benchmark_v2/`（13 个 Python 文件）、`scripts/benchmark_v2.sh`、`tests/e2e/benchmark_v2_smoke_test.sh`（共约 2700 行）：多工具选型框架与单编码器场景无关，性能测量由 `tests/e2e/test_performance.sh` 覆盖。
- 未用的 `FrameAccumulator` 与 `retainedRecordBytes`（分帧职责已由共享 `FrameAccumulator` 组件收口）。
- 无生产调用点的纯查询 API `compressionFormatExtension`、`supportedCompressionFormats` 及其单测。

### 文档

- **README 收口 + 格式族契约**：首屏精简为单段格式族说明并补齐契约要点——本实现为 `fqc-sequential/v2`（magic `46 51 43 56 32 0D 0A 1A`，`FQCV2\r\n\x1A`），与 [fq-compressor-rust](https://github.com/holtwood-genomics/fq-compressor-rust)（`fqc-indexed/v2`，magic `89 46 51 43 0D 0A 1A 0A`）同名但格式不兼容、不能互相解码；`.fqc` 扩展名不能判定格式，reader 必须检查 archive magic。新增同名二进制 `fqc` 的 `PATH` 覆盖风险提醒（`which fqc` 确认实际调用实现）。
- **文档拆分**：构建、工具链与质量门禁从 README 独立成文，新增 `docs/building.md`（README 以链接引用）；`docs/fastq-compression-survey.md` 的 README 引用改为 `#` 锚点链接。对应 openspec 变更 `document-fqc-format-family` 已归档（spec 合并入 `openspec/specs/format-governance/`，变更目录移入 `changes/archive/`，`project.md` capability 表与 Archived changes 表同步）。
- **postmortem 文档整理**：7 篇复盘文档统一中英混排表述、标点（`--` → `——`）、补充已随项目瘦身删除的基线/台账文件说明，无技术内容变更。
- **路线图关账**：阶段 H 标为完成；README / ARCHITECTURE / 开发历程同步并行解析后的数据流与合成性能。
- **真实语料验收**：新增 `docs/real-corpus.md` 与 `scripts/fetch_real_corpus.sh`。公开切片上 Illumina WXS 压缩比 4.15×（优于合成 2.96×），人类 MinION 1.96×（劣于合成，质量流近满字母表）；`--quality-level 7` 仍未过门槛。
- `README.md` 清理指向已删除文件的死链（`README.en.md`、`performance/INDEX.md`），移除"下载二进制/多平台发布"等产品 closeout 措辞，回归以源码构建为主的项目说明。
- `ARCHITECTURE.md` 软化"发布鉴定"措辞，与业余练手定位对齐。
- `include/fqc/io/compressed_stream.h` 注释对齐实际能力：仅 gzip 可解压，bzip2/xz/zstd 仅做 magic 检测后拒绝（fail-closed），不再营造"多格式支持"的假象。

### 测试

- 新增 `WriterFailureAbortsReaderWithoutDeadlock`（死锁验证）、`PairedRun`、`InitialRecordsEmittedFirst` 及 SPSC 队列中止场景单测。
- clang-debug / clang-asan（ASan+UBSan）/ clang-tsan（TSan）三套构建下全部 8/8 通过，无内存错误与数据竞争。
- 阶段 E：新增队列计数器单测（满/空阻塞计数、高水位、压测 pushes==pops）与流水线统计不变量集成测试（四条队列计数 == 帧数、wall/encode 非零）；clang-debug 与 clang-tsan 9/9 通过；A/B 同窗口对比（基线 vs 阶段E，64MiB random ×5）压缩比完全一致（2.9588/2.8403），吞吐差异在环境噪声区间内（无可见回退）。

### 构建

- 修复 `scripts/build.sh` 调用已删除的 `install_deps.sh` 的隐患，缺失 Conan 工具链时改为明确报错与指引。
- 修正 `tests/README.md` 对已删除 `acceptance.sh` 与 `benchmark_v2_smoke_test.sh` 的失效引用。
