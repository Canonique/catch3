<a id="top"></a>
# Catch3 roadmap

**Catch3** (formally **The Catch3 Verification Platform™**) is a local-first,
native C++ verification platform built for developer machines and CI: unit
testing, property testing, mocking, per-test coverage, change-impact selection,
mutation testing, guided test generation, micro-benchmarking, memory and
resource safety, architecture and ABI checks, and developer diagnostics, all
driven by a runner of its own. Two rules hold for every step:

- **Familiar test-writing API, no Catch2 compatibility guarantee.** Catch3
  began as a fork of Catch2 3.16.1; it keeps the test macros and the `Catch::`
  names in practice, but does not guarantee compatibility with Catch2.
  [The release notes](release-notes.md#top) list every difference. Everything
  else is Catch3's own: the runner replaced Catch2's session, command line and
  reporters, the build names are `Catch3`, existing pre-rename headers live
  under `Progmasoft/Catch3/`, and new capabilities live under
  `Canonique/Catch3/` in `Canonique::Catch3`.
- **Nothing is claimed before it is tested.** A feature is listed as done when
  its tests run in CI on Windows, Linux and macOS.

The steps are ordered by what each one builds on.

| Step | Capability | State |
| --- | --- | --- |
| 1 | Native property testing: choice-sequence shrinking, combinators, state machines, statistics, targeted search, example database, differential and metamorphic oracles | done; see [Native property testing](progmasoft-properties.md#top) |
| 2 | The Catch3 runner (parallel workers, retries, bisection, quarantine, adaptive timeout detection, history, sharding, reports) | done; see [The Catch3 runner](progmasoft-runner.md#top) |
| 3 | Mocking | done; see [Mocking](progmasoft-mocking.md#top) |
| 4 | Per-test code coverage | done; see [Per-test coverage](progmasoft-runner.md#per-test-coverage) |
| 5 | Change-impact test selection and test prioritization | done; see [Choosing and ordering tests](progmasoft-runner.md#choosing-and-ordering-tests) |
| 6 | Mutation testing | done; see [Mutation testing](progmasoft-runner.md#mutation-testing) |
| 7 | Coverage-, mutation- and history-guided test generation | done; see [Guided test generation](progmasoft-properties.md#guided-test-generation) |
| 8 | [Micro-benchmarking](#8-micro-benchmarking) | done; see [Micro-benchmarking](micro-benchmarking.md#top) |
| 9 | [Test environment](#9-test-environment) | done; see [Virtual clock](progmasoft-catch3.md#virtual-clock), [Isolated filesystem](progmasoft-catch3.md#isolated-filesystem) and [Fixture lifecycle extensions](progmasoft-catch3.md#fixture-lifecycle-extensions) |
| 10 | [Output comparison](#10-output-comparison) | done; see [Structured snapshots](progmasoft-catch3.md#structured-snapshots-json-xml-binary), [Approval testing](progmasoft-catch3.md#approval-testing) and [Golden master testing](progmasoft-catch3.md#golden-master-testing) |
| 11 | [Asynchrony and concurrency](#11-asynchrony-and-concurrency) | done; see [Async testing](progmasoft-catch3.md#async-testing) and [Concurrency testing](progmasoft-catch3.md#concurrency-testing) |
| 12 | [Faults, networks and deterministic simulation](#12-faults-networks-and-deterministic-simulation) | planned |
| 13 | [Property extensions](#13-property-extensions) | planned |
| 14 | [Compile-time, contracts, architecture and ABI](#14-compile-time-contracts-architecture-and-abi) | planned |
| 15 | [Memory safety, resources and performance](#15-memory-safety-resources-and-performance) | planned |
| 16 | [Developer workflow, hermeticity and diagnostics](#16-developer-workflow-hermeticity-and-diagnostics) | planned |

Steps are numbered in the order they were planned; the order of work is 4,
9, 10, 5, 6, 7, 11, 12, 13, 14, then 8 and 15 together, followed by 16.
Steps 9 and 10 are small and most later steps use them; steps 8 and 15 both
measure.

## 2. The Catch3 runner

Catch2's runner executed the tests of one binary in one process. The
features that follow need more: they run each test in isolation, under
coverage or mutation, and decide which tests to run and in which order. The
Catch3 runner replaced Catch2's in every test binary:

- tests run in parallel worker processes that take the next test when they
  are free; a crash or hang ends one test, not the run;
- failures are retried alone, which tells deterministic, flaky and
  order-dependent failures apart, and the test that leaves state behind is
  found by bisection;
- a history of verdicts and durations drives quarantine, adaptive time
  limits, predictive ordering, incremental runs, replay and analytics;
  an incremental run fingerprints the whole binary with the files and
  variables declared as inputs; next is a fingerprint per test, from the
  code and the files that test reaches, so that a change reruns only the
  tests it touches;
- tests are selected by change, by past failure or by prediction, and
  sharded by a stable hash or by duration;
- tags declare dependencies, shared resources, serial tests, time limits and
  retries;
- every failure gets a category, a signature and an analysis;
- reports are console, JUnit XML with flaky and rerun elements, JSON and a
  trace; the discovery listing has a fixed, versioned format;
- reports of other frameworks are imported, so their tests get the same
  history, flaky detection, quarantine and analytics;
- every test gets a temporary directory of its own;
- its command line is parsed by a hand-written, typed parser, like the other
  Progmasoft tools.

## 3. Mocking

Mocks report through Catch2's assertion path: expectations with call counts,
argument matchers built on Catch2's matchers, sequences, actions and default
actions (`CATCH3_ON_CALL`), for virtual interfaces, for non-virtual functions
reached through a template parameter, and for free functions behind a seam.
Unexpected calls and unmet expectations fail the test case that owns the mock;
`NiceMock` and `NaggyMock` allow calls nothing was expected of. See
[Mocking](progmasoft-mocking.md#top).

## 4. Per-test code coverage

The runner runs each test case of an instrumented binary on its own and keeps
one coverage profile per test: LLVM source-based coverage with Clang and GCC's
gcov format with GCC. The result is a map from each test to the lines and
branches it reaches, plus the usual combined report.

## 5. Change-impact selection and prioritization

With the per-test map, the runner selects the tests whose covered lines a
change touches, taking the change from Git, and runs those first. Ordering
uses failure history, duration and coverage of the change, so that a failing
run fails early. A full run remains one option away, and the selection is
reported, never silent.

## 6. Mutation testing

The runner makes small changes to the code under test, such as a flipped
comparison or a removed call, rebuilds, and runs the tests that cover the
changed line. A mutation that no test detects points at a missing assertion.
The per-test coverage map keeps this affordable: only covering tests run for
each mutant.

## 7. Test generation

The property engine already records choice sequences. Test generation feeds
those sequences from three sources:

- **coverage-guided:** choice sequences that reach new coverage are kept and
  mutated further, as a fuzzer keeps inputs, so property tests explore code
  that random inputs miss;
- **mutation-guided:** inputs are searched for that tell a surviving mutant
  from the original program, and become new regression examples;
- **incremental:** examples found in earlier runs, kept in the example
  database, seed the next run, so the search continues where it stopped.

Generated examples are written as ordinary Catch2 test cases or stored replay
tokens, so they run without the generator.

## 8. Micro-benchmarking

Micro-benchmarking is a native capability of Catch3 in `Canonique::Catch3`,
driven by the Catch3 runner with zero external dependencies:

- **bias-controlled measurement:** randomized interleaved A/B blocks across
  compared candidates, multi-process ASLR averaging, adaptive bootstrap
  confidence-interval stopping, environment preflight auditing, and
  zero-overhead batched `setup`/`work`/`teardown`;
- **multi-dimensional counters:** wall and thread CPU timing, platform-native
  counters with zero external dependencies (thread-scoped Linux
  `perf_event_open` events such as cycles, instructions, branches and cache
  misses when permitted; process-scoped macOS `proc_pid_rusage` instructions,
  cycles and page faults without root; thread-scoped Windows
  `QueryThreadCycleTime` plus process memory counters), thread-local
  `allocs/op` and `bytes/op` profiling, and deterministic instruction-count /
  cache-simulation mode for low-noise CI gates;
- **publication-grade statistics and comparison:** tail latencies (`p50` to
  `p99.9`), multimodality/drift diagnostics, Big-O complexity fitting,
  built-in Mann-Whitney U + Hodges-Lehmann CI + Cliff's delta + SESOI
  thresholds, multi-binary comparative runs (`--compare-binary`), and hot
  disassembly / flamegraph diagnostics.

## 9. Test environment

What most later steps stand on:

- **fixture lifecycle extensions:** setup and teardown beyond a constructor
  and a destructor, with resources a fixture owns and releases in a defined
  order, also when a test fails or is retried;
- **a virtual clock:** time-dependent code is tested without waiting for real
  time to pass; a test advances the clock itself;
- **isolated filesystems:** each test gets a directory of its own, removed
  after it, so filesystem operations are tested without touching anything
  else.

## 10. Output comparison

Extends the text snapshots of `<Progmasoft/Catch3/Snapshot.hpp>`:

- **structured snapshots:** JSON, XML and binary data are compared by
  structure, so a reordered key or changed whitespace is not a difference
  unless the test says it is;
- **approval testing:** a run writes the output it received beside the
  approved reference, and a runner command approves it;
- **golden master testing:** the current behavior of a system is recorded as
  reference outputs and kept from changing unnoticed.

## 11. Asynchrony and concurrency

- **async testing:** futures, promises and callbacks are awaited with time
  limits on the virtual clock of step 9;
- **concurrency testing:** races and deadlocks are looked for by exploring
  thread interleavings systematically, with deadlock detection and, where the
  compiler has it, ThreadSanitizer.

## 12. Faults, networks and deterministic simulation

- **fault injection:** allocation, disk, network and system-call failures
  are made to happen under the test's control;
- **failure-point and OOM sweeping:** automatically re-runs a test injecting
  single-point allocation or I/O failures sequentially at call #1, #2, ..., #N
  along the executed path (with optional bounded multi-failure and recovery-path
  exploration) and asserts clean error recovery with zero memory or resource
  leaks;
- **network simulation:** latency, lost connections, packet loss and
  timeouts are simulated, without a real network;
- **deterministic simulation testing:** unifies the virtual clock, seeded RNG,
  fault injection, network simulation and a deterministic cooperative scheduler
  under a single replayable seed.

## 13. Property extensions

- **combinatorial and pairwise testing:** generators that cover parameter
  combinations systematically, with an optimized set of combinations;
- **statistical testing:** checks of probability distributions, randomness
  and other statistical properties;
- **parallel property trials:** the trials of one property run on the
  runner's workers;
- **native fuzzing:** the property engine's choice sequences are mutated
  under per-test coverage (step 4), as a fuzzer does.

## 14. Compile-time, contracts, architecture and ABI

- **compile-time testing:** expressions, types and templates are verified at
  compile time, beyond Catch2's `STATIC_REQUIRE`;
- **negative compilation testing:** code that must not compile is shown to
  fail to compile, through the build systems Catch3 supports;
- **contract testing:** preconditions, postconditions and invariants, and the
  contract violations a test expects;
- **architecture testing:** native C++ structural rules verifying `#include`
  and layer dependencies, include-cycle freedom, forbidden headers, header
  self-containment, and namespace/symbol/file boundaries;
- **ABI and layout compatibility testing:** `sizeof`/`alignof`/field-offset
  layout snapshots and exported symbol/ABI diffing across versions and commits.

## 15. Memory safety, resources and performance

- **native leak detection and allocation tracking:** zero-flag per-test leak
  detection (`operator new/delete` and C allocator hooks) plus scoped
  allocation assertions (`CATCH3_EXPECT_NO_ALLOCATIONS`, max allocation count
  and byte bounds);
- **guard allocator (`--memory-guard`) and sanitizer runner integration:**
  opt-in native guard allocator detecting heap double-free, heap use-after-free
  (quarantine pages and poison checks) and heap buffer overflow (guard pages
  and redzone canaries) without special compiler flags, paired with first-class
  `ASan`/`LSan`/`TSan`/`UBSan`/`MSan` runner report parsing and per-test
  attribution for supported stack, global, data-race and UB defects detected in
  instrumented builds;
- **resource leak detection and usage limits:** per-test before/after snapshots
  catching leaked file descriptors or Windows handles, stray detached threads,
  stray child processes and temporary files, alongside per-test CPU, memory and
  descriptor limits;
- **performance regression testing:** regressions between versions are
  detected automatically from the benchmarks of step 8 and the runner's
  history.

## 16. Developer workflow, hermeticity and diagnostics

- **determinism and hermeticity matrix checking:** proactive cross-runs across
  reversed/random orders, varying locales/timezones (`LC_ALL`/`TZ`) and worker
  counts to surface hidden global state and order dependence early;
- **interactive watch mode (`--watch`):** OS file watchers paired with step 5's
  change-impact selection to rebuild and re-run only impacted tests on save;
- **inline snapshots and interactive approval review TUI:** source-embedded
  inline snapshots and a keyboard diff-review TUI for `--approve`;
- **SARIF export and local interactive dashboard:** `--sarif=FILE` reporting
  for surviving mutants, architecture/ABI violations and memory/resource/sanitizer
  diagnostics in code-scanning tools, plus an offline local dashboard (`--ui`)
  for test history, flaky trends, coverage heatmaps, mutation scores and
  benchmark distributions.
