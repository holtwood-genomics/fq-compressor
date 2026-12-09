# Tasks: fully-static-portable-release

## 1. 链接与构建

- [x] 1.1 `src/CMakeLists.txt` 产品 `fqc` 目标加 `-static -Wl,--strip-all -rtlib=compiler-rt -unwindlib=libunwind`（仅 `FQC_PORTABLE` + Linux + Clang）
- [x] 1.2 测试/开发工具链接路径不受影响（debug/ASan/TSan 全部通过）
- [x] 1.3 `scripts/check_portable_runtime.sh` 改为 readelf 拒绝 `INTERP`；非 ELF 输入不误判通过

## 2. CI / Release 门禁

- [x] 2.1 CI `release-build` 跑静态性检查 + 固定 digest Alpine/musl 容器 `/fqc --version`
- [x] 2.2 Release workflow 在 musl-only userland 跑完整 compress/verify/decompress/cmp round-trip
- [x] 2.3 Release staging 生成 `RUNTIME_VERSIONS.txt`（构建侧 glibc/LLVM runtime 包版本）

## 3. 许可证与文档

- [x] 3.1 `THIRD_PARTY_NOTICES.md` 补 glibc LGPL-2.1-or-later 全文、源码与重建路径；LLVM runtime 章节措辞准确化
- [x] 3.2 `NOTICE` 描述 fully static 内含物与重建支持
- [x] 3.3 README / `docs/building.md` / OpenSpec spec 与项目平台契约同步

## 4. 对抗性复审

- [x] 4.1 pinned Zig + glibc 2.17 动态基线路线完整实现并功能验证（22/22 测试、CentOS 7 round-trip）
- [x] 4.2 发现性能回退并用交错 A/B benchmark 量化：B/A=1.29（0.74s vs 0.57s 中位数）
- [x] 4.3 归因到 `zig cc` `-O3`→`-O2` 降级与 thin-LTO 后端优化级别不可控；`-Xclang -O3` 透传修复端到端无效
- [x] 4.4 否决 Zig 路线并回滚到 fully static；纠正 musl 43% 惩罚的测量伪影归因
- [x] 4.5 54 MiB 语料验证 fully static 与对照输出字节一致（archive sha256 相同）
