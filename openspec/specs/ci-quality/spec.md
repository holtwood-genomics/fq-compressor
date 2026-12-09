# CI Quality Gates Specification

## ADDED Requirements

### Requirement: Sanitizer and concurrency gates are hard CI requirements
The CI SHALL run ASan+UBSan and TSan against the full test suite, and a failure in
either SHALL fail the build.

#### Scenario: Data race is introduced
- **GIVEN** a change introducing a data race in pipeline code
- **WHEN** the thread-sanitizer job runs the test suite
- **THEN** the job SHALL fail with `halt_on_error=1`

### Requirement: Release configuration is compiled, tested, and runtime-baseline gated in CI
The CI SHALL build the Release configuration (IPO/LTO) with `FQC_PORTABLE=ON` on every
push and run the test suite against it, so Release-only breakage and non-portable
`-march=native` artifacts are caught before tagging. The product executable SHALL be a
fully static single-file binary with no dynamic interpreter, so that neither the host
libc version nor installed runtime packages affect execution. CI SHALL reject any ELF
`INTERP` segment in the artifact and SHALL smoke-test the binary in a fixed-digest
musl-only userland container (an environment without glibc).

#### Scenario: Release-only compile failure
- **GIVEN** a change that compiles in Debug but fails under Release/IPO flags
- **WHEN** the release-build job runs
- **THEN** the job SHALL fail

#### Scenario: Portable artifact regains any dynamic dependency
- **GIVEN** a linker or toolchain change that adds a dynamic interpreter or shared-library dependency
- **WHEN** the portable runtime check runs
- **THEN** the job SHALL fail before the artifact can be published

#### Scenario: Portable artifact cannot run without glibc
- **GIVEN** a regression that reintroduces a runtime libc dependency
- **WHEN** the musl-only container smoke test runs
- **THEN** the job SHALL fail before the artifact can be published

### Requirement: Fuzzing is a gated and scheduled quality activity
The repository SHALL maintain libFuzzer harnesses for the FASTQ parser and the archive
reader, run them briefly on every push and for a longer session on a nightly schedule,
and surface crash artifacts when a run fails.

#### Scenario: Fuzzer finds a crash
- **GIVEN** an input that triggers a sanitizer failure inside a harness
- **WHEN** the fuzz job runs
- **THEN** the job SHALL fail and upload the crash artifact

### Requirement: Static analysis and note-integrity gates are hard CI requirements
The CI SHALL run clang-tidy with warnings-as-errors on production sources, check
clang-format, and verify agent decision notes; any failure SHALL fail the build.

#### Scenario: clang-tidy warning
- **GIVEN** a change introducing a clang-tidy warning on a production source
- **WHEN** the clang-tidy job runs
- **THEN** the job SHALL fail
