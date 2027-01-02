# Catch3 additions

Catch3 keeps Catch2's API for writing tests, its macros and the
`Catch::` namespace, and replaces Catch2's runner with its own. The
[Catch3 runner](progmasoft-runner.md#top) runs tests in parallel worker
processes and adds retries, flaky-test detection, quarantine, history,
predictive ordering, test selection, sharding, time limits and failure
analysis. The headers from before the rename to Canonique are in the
`Progmasoft/Catch3` include tree; the files of the engine that come from Catch2
keep its BSL-1.0 license, and Catch3's own API there is in the
`Progmasoft::Catch3` namespace.

Features added since the rename are in the `Canonique/Catch3` include tree and
the `Canonique::Catch3` namespace: the isolated filesystem, fixture lifecycle,
structured snapshots, approval and golden master testing, micro-benchmarking,
deterministic async testing, and concurrency testing. Their macros start
with `CATCH3_`. `<Canonique/Catch3.hpp>` includes `<Progmasoft/Catch3.hpp>` and
all of them; `<Progmasoft/Catch3.hpp>` does not include them.

## Property testing

Catch3 has two property APIs. [Native property testing](progmasoft-properties.md#top)
with `ForAll` and strategies is the full engine: every combination of
strategies shrinks, failures replay from a token and from an example database,
and it adds state machines, statistics, targeted search and differential and
metamorphic oracles. New tests should use it. The value-shrinking
`CheckProperty` API described here remains supported for existing tests.
[The roadmap](progmasoft-roadmap.md#top) lists what comes next.

`<Progmasoft/Catch3.hpp>` is the umbrella header. It brings in the engine's
`Progmasoft/Catch3/All.hpp` as well as Catch3's own extensions, so it is convenient but
increases compile time. Include individual headers when a translation unit only
needs a narrow part of the API.

```cpp
#include <Progmasoft/Catch3.hpp>

TEST_CASE("integer values stay in their requested domain", "[property]") {
    CATCH3_CHECK_PROPERTY(
        Progmasoft::Catch3::Integer<int>(1, 100),
        [](int value) { return value > 0; },
        Progmasoft::Catch3::PropertyOptions{
            .Trials = 250,
            .Seed = 0xC0FFEE,
            .MaxShrinkSteps = 200});
}
```

The current property API is split into these headers:

- `<Progmasoft/Catch3/Random.hpp>`: portable SplitMix64 sequence, unbiased
  bounded sampling, inclusive integer ranges, and per-trial seed derivation.
- `<Progmasoft/Catch3/Generator.hpp>`: user-defined generation/shrinking pair.
- `<Progmasoft/Catch3/Generators/Integer.hpp>` and `Boolean.hpp`: built-in
  scalar strategies with deterministic shrink candidates.
- `<Progmasoft/Catch3/Generators/Vector.hpp>`, `Tuple.hpp`, `Element.hpp` and
  `Text.hpp`: composite strategies described under
  [Composite generators](#composite-generators).
- `<Progmasoft/Catch3/Property.hpp>`: trial execution and structured results.
- `<Progmasoft/Catch3/Assertions.hpp>`: `CATCH3_CHECK_PROPERTY`, which reports
  the failing trial, replay seed, reason, and minimized counterexample through
  Catch2's normal assertion/reporting path.

`PropertyOptions::Seed` is a stable root seed. Each trial receives a seed derived
from the root and its zero-based trial index, so the reported replay seed can be
used to reproduce that trial independently. The default generator is also stable
across standard-library implementations; it does not rely on the implementation-
defined output sequence of `std::uniform_int_distribution`.

Shrinking is deterministic and greedy: candidates are tested in the order
provided by the generator, and the first still-failing candidate is selected.
`MaxShrinkSteps` bounds predicate evaluations during minimization. The result is
therefore a useful locally minimized counterexample, not a claim of a globally
minimal value. A false predicate or an exception from the predicate fails the
property. Exceptions from generation or shrinking are reported as execution
errors, distinct from an ordinary failing property.

A failing report ends with the line
`replay: set PropertyOptions::ReplayTrialSeed to <seed>`. Setting that option
runs exactly one trial with the given seed, including its shrinking, and
ignores `Seed` and `Trials`; the reported trial number is then 1. This
reproduces a failure from a CI log without rerunning the trials before it.

```cpp
Progmasoft::Catch3::PropertyOptions{ .ReplayTrialSeed = 1234567890123456789ULL }
```

### Composite generators

A property of this API receives one generated value, so several arguments
are passed as one tuple ([`ForAll`](progmasoft-properties.md#top) takes any
number of strategies instead and passes each value as its own argument):

```cpp
using namespace Progmasoft::Catch3;

CATCH3_CHECK_PROPERTY(
    Tuple(Vector(Integer<int>(0, 100), 0, 20), Text("abc", 1, 8)),
    [](const std::tuple<std::vector<int>, std::string> &input) {
        return Accepts(std::get<0>(input), std::get<1>(input));
    },
    PropertyOptions{ .Trials = 500 });
```

- `Tuple(generators...)` draws its components strictly left to right from the
  trial's random source and shrinks one component at a time: every candidate
  of the first component, then every candidate of the second, and so on.
- `Vector(element, minimumSize, maximumSize)` draws a length in the inclusive
  range and then the elements in index order. `Text(alphabet, minimumLength,
  maximumLength)` does the same for byte strings over the given alphabet;
  `PrintableAscii()` is the default alphabet. Both shrink in a fixed order:
  the shortest allowed prefix, the first and second half, the value with one
  element removed, and finally the value with one element simplified. A
  shrunk value is never shorter than its minimum, each step offers at most
  256 candidates, and a size limit above 1,048,576 elements is rejected.
- `Element(values)` picks uniformly from a fixed non-empty list. The list
  order is the simplicity order: a value shrinks to the values listed before
  it. `Text` treats its alphabet the same way, so put the simplest value or
  character first.

Counterexamples of tuples, pairs and vectors are printed element by element,
for example `{ 7, { true, false }, "text" }`. This does not depend on Catch2's
optional tuple or range string makers, so the report is the same whatever
configuration macros a client defines. Scalars still use `Catch::StringMaker`,
including user specializations.

Invalid factory arguments, such as an empty alphabet or a minimum above its
maximum, throw `std::invalid_argument`; a client built without exceptions
gets the message on standard error followed by `std::abort`.

Mapped, filtered and dependent generators and state machines are not part of
this module; the strategies of [native property testing](progmasoft-properties.md#top)
provide them. Shrinking a composite value here is greedy and local like scalar
shrinking: it finds a small counterexample, not a provably smallest one.

## Snapshots

`<Progmasoft/Catch3/Snapshot.hpp>` provides file-backed text snapshots through
`CompareSnapshot(name, actual, options)`. The directory is supplied explicitly;
names are restricted to portable ASCII filename characters and cannot contain
path separators. CRLF and CR are normalized to LF by default, with no trimming
or other content rewriting.

Ordinary comparisons never write files. `SnapshotUpdateMode::kCreateMissing`
creates only absent snapshots, while `kAlways` explicitly permits replacement.
The result reports a match, create/update, mismatch with a one-based first
difference location, invalid input, or I/O failure. `CATCH3_CHECK_SNAPSHOT`
combines this result with Catch2's normal assertion reporting. Keep snapshots
under a directory owned by the test suite and enable replacement only for an
intentional update run.

```cpp
const Progmasoft::Catch3::SnapshotOptions options{
    .Directory = "tests/snapshots",
};
CATCH3_CHECK_SNAPSHOT("rendered-report", RenderReport(), options);
```

### Structured snapshots (JSON, XML, binary)

`<Canonique/Catch3/StructuredSnapshot.hpp>` compares structured output. Each
format has an in-memory comparison, a snapshot in `<Directory>/<name><ext>` with
the same `UpdateMode` as text snapshots, and a `CHECK` and a `REQUIRE` macro:

| Format | Comparison | Snapshot | Macros |
| --- | --- | --- | --- |
| JSON | `CompareJsonStructure` | `CompareJsonSnapshot` | `CATCH3_{CHECK,REQUIRE}_JSON_SNAPSHOT` |
| XML | `CompareXmlStructure` | `CompareXmlSnapshot` | `CATCH3_{CHECK,REQUIRE}_XML_SNAPSHOT` |
| Binary | `CompareBinaryData` | `CompareBinarySnapshot` | `CATCH3_{CHECK,REQUIRE}_BINARY_SNAPSHOT` |

```cpp
#include <Canonique/Catch3/StructuredSnapshot.hpp>

Canonique::Catch3::JsonSnapshotOptions options;
options.Directory = "tests/snapshots";
CATCH3_CHECK_JSON_SNAPSHOT("report", RenderReport(), options);
```

A mismatch names the first difference in `DifferencePath` (JSON and XML) or
`DifferenceOffset` with both sizes (binary). A snapshot is pretty-printed where
that compares equal to the output, and stored as the output otherwise, so a
snapshot that was just written matches. `kAlways` also replaces a stored file
that cannot be parsed.

JSON:

- Numbers are compared by their exact decimal value, so `1.50`, `1.5` and
  `15e-1` are equal, and integers beyond 2^53 are told apart. `NumberTolerance`
  accepts an absolute difference and is zero by default. `NaN` and `Infinity`
  are not JSON and are rejected.
- Key order is ignored unless `IgnoreKeyOrder` is false. Array order counts.

XML:

- Attribute order and comments are ignored unless `IgnoreAttributeOrder` or
  `IgnoreComments` is false.
- With `IgnoreWhitespace`, the default, white space between elements is layout,
  and the text of an element that holds nothing else is trimmed. In mixed
  content (text beside elements) white space is part of the text. Text in a
  CDATA section and below `xml:space="preserve"` is kept as it is.
- Adjacent text and CDATA sections are one text, so `<![CDATA[x]]>` equals `x`.
- Processing instructions are compared. The XML declaration and the document
  type are not. Namespace prefixes and `xmlns` attributes are compared as
  written; namespaces are not resolved.
- A document has one root element and at most 512 levels.
- A path such as `/report[1]/suite[2]@passed` numbers an element among its
  siblings of the same name.

### Approval testing

`<Canonique/Catch3/Approval.hpp>` provides `VerifyApproval` and
`VerifyBinaryApproval` for text, JSON, XML and binary baselines stored as
`<Directory>/<name>.approved.<ext>`:

- A check first removes `<Directory>/<name>.received.<ext>` of an earlier run.
  On a missing baseline or a mismatch it writes the output of this run there,
  atomically, and never changes the approved file.
- `ApprovalOptions::Scrubbers` applies deterministic transformations (such as
  `ReplaceSubstringScrubber`, `NormalizeLineEndingsScrubber` and
  `StripTrailingWhitespaceScrubber`) before comparing or writing.
- An `Extension` may not have a part named `received`, which would make the
  approved name ambiguous. Two tests must not use one name in one directory.
- Accept received files with [`--approve`](progmasoft-runner.md#approving-received-outputs).
  Macros: `CATCH3_CHECK_APPROVAL`, `CATCH3_REQUIRE_APPROVAL`,
  `CATCH3_CHECK_BINARY_APPROVAL`, `CATCH3_REQUIRE_BINARY_APPROVAL`.

### Golden master testing

`<Canonique/Catch3/GoldenMaster.hpp>` provides `VerifyGoldenMaster`, which runs
a batch of named `GoldenMasterCase<Input>` values through a producer and
compares or records every output in `<Directory>/<case>.approved.<ext>`:

- `GoldenMasterMode::kVerify` detects drift and writes `.received` files.
- `GoldenMasterMode::kRecordMissing` records absent baselines and checks the
  others; `GoldenMasterMode::kRecordAll` stores the output of every case that
  differs from its file in any byte.
  `GoldenMasterModeFromEnvironment("CATCH3_UPDATE_GOLDEN")` maps environment
  settings to a mode.
- Outputs are text, JSON, XML or binary, with scrubbers for all but binary.
  Case names must differ in more than letter case, since some filesystems do
  not tell them apart. `GoldenMasterResult::Describe()` summarizes a batch.
  Macros: `CATCH3_CHECK_GOLDEN_MASTER`, `CATCH3_REQUIRE_GOLDEN_MASTER`.

## Virtual clock

`<Progmasoft/Catch3/VirtualClock.hpp>` provides `VirtualClock`, a clock whose
time moves only when the test moves it. It meets the Clock requirements of
`<chrono>` (steady, nanoseconds), so code that takes its clock as a template
parameter, or as a function returning `now()`, runs against it unchanged, and
a test of a timeout or an expiry takes no real time.

```cpp
using Progmasoft::Catch3::VirtualClock;
using namespace std::chrono_literals;

VirtualClock::Scope time;                 // the clock at zero, no timers
Cache<VirtualClock> cache(30s);
cache.Put("key", 1);
VirtualClock::Advance(31s);
CHECK_FALSE(cache.Get("key"));
```

- `Advance(step)` and `AdvanceTo(time)` move the clock forward and refuse to
  move it back. `SleepFor(step)` is `Advance` under the name code under test
  would use in place of `std::this_thread::sleep_for`.
- `After(delay, action)` sets a timer and returns its id for `Cancel(id)`.
  Timers run when an advance passes their time, in time order and, at the same
  time, in the order they were set; each sees `now()` at its own time. A timer
  may set others, which run in the same advance when they fall within it. A
  zero delay runs at the next advance, even `Advance(0s)`.
- `RunUntilIdle(limit)` advances from timer to timer until none is left and
  returns how many ran; more than `limit` (100000 by default) is an error,
  since timers that keep setting each other would never end.
- `NextTimerTime()` returns the `time_point` of the earliest scheduled timer
  (or `std::nullopt` when idle). `AdvanceNext()` advances to and executes the
  earliest timer; `AdvanceNextBefore(limit)` does the same only if that timer
  falls at or before `limit`.
- `Pending()` counts the timers that wait; `Reset()` sets the clock to zero and
  drops them. A `VirtualClock::Scope` resets when it is made and when it is
  destroyed, so a test neither sees nor leaves time or timers of another.

The clock is one per process. One thread advances it, and timers run on that
thread; any thread may read `now()`. Tests that use it in parallel worker
processes of the Catch3 runner are independent, but two tests of one process
must not use it at the same time (`--in-process` runs them one after another).

## Async testing

`<Canonique/Catch3/Async.hpp>` provides deterministic async testing primitives
built on `VirtualClock`, in `namespace Canonique::Catch3`, so futures,
promises, continuations, and callbacks can be awaited with virtual time limits
without sleeping in real time:

```cpp
using Canonique::Catch3::AsyncExecutor;
using Canonique::Catch3::Await;
using Canonique::Catch3::CallbackProbe;
using Canonique::Catch3::MakeDelayedFuture;
using Progmasoft::Catch3::VirtualClock;
using namespace std::chrono_literals;

VirtualClock::Scope time;
auto future = MakeDelayedFuture(50ms, [] { return 21; })
                  .Then([](int value) { return value * 2; });
CHECK(Await(future, 100ms) == 42);

AsyncExecutor executor;
CallbackProbe<int> onEvent;
executor.PostAfter(20ms, [&] { onEvent(7); });
CATCH3_AWAIT_REQUIRE(onEvent, 50ms);
CHECK(onEvent.LastCall()->Arg<0>() == 7);
```

- **`AsyncPromise<T>` and `AsyncFuture<T>`** (including `<void>`):
  virtual-clock-friendly future/promise pairs with `Future`, `SetValue`,
  `SetException`, `Cancel` (storing `AsyncCancelledError`), `IsReady`,
  `HasValue`, `HasException`, `IsCancelled`, `Get`, `Then`, and `OnComplete`.
  Factory helpers include `MakeReadyFuture`, `MakeFailedFuture`, and
  `MakeDelayedFuture`.
- **Combinators:** `WhenAll(futures...)` resolves when every input future
  completes or fails on the first error; `WhenAny(futures...)` resolves with
  the index and value of the first future to settle.
- **`CallbackProbe<Args...>`:** callable recorder capturing invocation count,
  arguments, and `VirtualClock::now()` timestamps for each call (`CallCount`,
  `WasCalled`, `Calls`, `LastCall`, `Reset`).
- **`AsyncExecutor`:** schedules deferred tasks (`Post`, `PostAfter`,
  `PostAsync`, `PostAfterAsync`) on `VirtualClock` and drives them via
  `RunPending`, `RunFor`, `RunUntilIdle`, and `Pending`.
- **Awaiting and timeout assertions:** `Await` (for `AsyncFuture`, `std::future`,
  `std::shared_future`, and `CallbackProbe`), `AwaitUntil(predicate, ...)`,
  `AwaitCalls(probe, count, ...)`, and `ExpectNeverReady(target, duration)`
  step `VirtualClock` deterministically up to the virtual timeout (throwing
  `AsyncTimeoutError` with virtual elapsed time and pending timer count on
  timeout). `CATCH3_AWAIT_CHECK`, `CATCH3_AWAIT_REQUIRE`,
  `CATCH3_AWAIT_TIMEOUT_CHECK`, and `CATCH3_AWAIT_TIMEOUT_REQUIRE` report
  through Catch3's assertion path.

## Concurrency testing

`<Canonique/Catch3/Concurrency.hpp>` provides deterministic interleaving
exploration, automatic deadlock and logical data-race detection, and
ThreadSanitizer-aware multi-thread stress testing in
`namespace Canonique::Catch3`:

```cpp
using Canonique::Catch3::ConcurrencyModel;
using Canonique::Catch3::ControlledMutex;
using Canonique::Catch3::ExploreInterleavings;
using Canonique::Catch3::SharedCell;
using Canonique::Catch3::YieldPoint;

auto result = ExploreInterleavings([](ConcurrencyModel &model) {
    auto mutex = std::make_shared<ControlledMutex>("counter.mutex");
    auto counter = std::make_shared<SharedCell<int>>(0, "counter");
    for (int i = 0; i < 2; ++i)
    {
        model.Thread([mutex, counter] {
            std::scoped_lock<ControlledMutex> guard(*mutex);
            const int value = counter->Read();
            YieldPoint();
            counter->Write(value + 1);
        });
    }
    model.Invariant([counter] { return counter->Inspect() == 2; });
});
CATCH3_CONCURRENCY_REQUIRE(result);
```

- **Systematic and randomized exploration:** `ExploreInterleavings` supports
  bounded-preemption depth-first search (`kBoundedPreemptionDfs`), seeded
  Probabilistic Concurrency Testing (`kPctRandom`), and exact single-schedule
  replay (`ReplayInterleaving` / `ExplorationStrategy::kReplayTrace`).
- **Controlled primitives:** `YieldPoint`, `ControlledMutex`,
  `ControlledCondVar`, `ControlledSemaphore`, `ControlledBarrier`,
  `ControlledAtomic<T>`, and `ControlledChannel<T>` drive the deterministic
  scheduler inside a model and fall back to standard synchronization outside
  one.
- **Defect detection:** wait-for-graph deadlock detection (AB-BA lock cycles,
  recursive self-deadlock, and all-threads-blocked states), lock-misuse checks,
  step-limit livelock detection, and happens-before vector-clock race detection
  via `SharedCell<T>`.
- **Real multi-thread stress & ThreadSanitizer:** `RunConcurrencyStress` and
  `RunConcurrencyStressWithState` launch synchronized OS threads with
  `IsThreadSanitizerActive()` awareness (`maxIterationsUnderTsan`).
- **Assertions:** `CATCH3_CONCURRENCY_CHECK` and `CATCH3_CONCURRENCY_REQUIRE`
  report failing schedules, defect categories, replay seeds, and thread traces
  through Catch3's assertion path.

## Isolated filesystem

`<Canonique/Catch3/IsolatedFilesystem.hpp>` provides `IsolatedFilesystem`, a
fresh temporary directory for one test, removed when it goes out of scope:

```cpp
using Canonique::Catch3::IsolatedFilesystem;

IsolatedFilesystem fs;
fs.WriteFile("config/app.ini", "mode=test\n");
CHECK(fs.ReadFile("config/app.ini") == "mode=test\n");
```

- `IsolatedFilesystem(prefix)` makes a unique directory under
  `std::filesystem::temp_directory_path()`, which the Catch3 runner points at
  the test's own temporary directory. `IsolatedFilesystem::Under` makes one
  under another parent.
- `WriteFile`, `WriteBytes`, `AppendFile`, `ReadFile`, `ReadBytes`,
  `CreateDirectory`, `CopyIn`, `Remove`, `Exists`, `IsFile`, `IsDirectory`,
  `FileSize`, `List` and `ListRecursive` take paths relative to `Root()`. Files
  are read and written in binary mode; listings are sorted.
- Call `Keep()` to leave the directory on disk. Read-only files are made
  writable before removal.
- `IsolatedFilesystem::WorkingDirectoryScope` changes the working directory of
  the process to `Root()` or a directory in it, and back at the end of the
  scope.

It protects a test against its own mistakes, not against hostile code:

- An operation refuses an absolute path, one that leads outside the root
  through `..`, a symbolic link or a junction, and one through a link whose
  target does not exist.
- `CopyIn` copies a link to a file as that file, wherever it is, so a directory
  of Bazel's runfiles can be copied. It refuses, before it copies anything, a
  link to a directory outside the source tree, one that leads nowhere, a cycle,
  a destination link that leads out of the root and a copy of a directory into
  itself.
- `Remove` and the destructor delete a link and never what it leads to, and
  nothing at all when the root or a directory above it has been replaced.
- It does not protect against another process or thread changing the tree
  while an operation runs, against a hard link to a file outside, or against
  code that uses a path from `Path()` after putting a link there.

## Fixture lifecycle extensions

`<Canonique/Catch3/Fixture.hpp>` adds setup and teardown hooks and resources
that are released in reverse order to Catch2's fixtures.

```cpp
using Canonique::Catch3::IsolatedFilesystem;
using Canonique::Catch3::LifecycleFixture;

class WorkspaceFixture : public LifecycleFixture
{
public:
    void SetUp() override
    {
        workspace = &Own<IsolatedFilesystem>("work-");
        OnTeardown([this] { /* runs before the workspace is removed */ });
    }

    void TearDown() override
    {
        if (TestFailed() && workspace != nullptr)
        {
            workspace->Keep();
        }
    }

    IsolatedFilesystem *workspace = nullptr;
};

CATCH3_FIXTURE_TEST_CASE(WorkspaceFixture, "Runs with explicit lifecycle")
{
    workspace->WriteFile("data.txt", "ok");
    CHECK(workspace->ReadFile("data.txt") == "ok");
}
```

A test case with sections runs once for every path to a leaf section. The
hooks belong to these runs, not to single `SECTION`s: nested sections are
inside one run.

| | `CATCH3_FIXTURE_TEST_CASE` | `CATCH3_PERSISTENT_FIXTURE_TEST_CASE` |
| --- | --- | --- |
| Fixture, `SetUp()`, `TearDown()`, release | every run | once for the test case |
| `BeforeEachRun()`, `AfterEachRun()` | every run | every run |

- A failed assertion, an exception and `SKIP()` end a run, and the hooks that
  pair with those that ran still run. A crash, such as a segmentation fault,
  runs nothing.
- If `SetUp()` fails, only the resources it took are released.
- `TestFailed()` is true after any failed assertion since `SetUp()` started,
  also one that did not end the test, and after a teardown error. `RunCount()`
  numbers the run from 1.
- What `AfterEachRun()`, `TearDown()` or the release of a resource throws fails
  the test case, is reported once and does not stop the other steps. This
  includes a throwing destructor of an owned object.
- `ResourceScope` also works alone in any `TEST_CASE`: `Own<T>(args...)`,
  `OwnWithDeleter(value, fn)` and `OnTeardown(fn)`.

## Structured results and XML

`<Progmasoft/Catch3/Results.hpp>` defines the model the runner's reports are
written from: a `RunResult` holds a `TestResult` per test, with its verdict,
failure category, history classification, flakiness, quarantine, failure
signature, analysis and replay command, and every `Attempt` with its
assertions, sections, benchmarks, captured output and the tests that ran
before it in the same process. `Summarize` counts the verdicts, and
`DescribeFailure` writes a failed attempt as text.
`<Progmasoft/Catch3/XmlWriter.hpp>` writes a run as deterministic JUnit XML
through `JUnitXmlWriter::Write` or `ToString`, with `<rerunFailure>` and
`<flakyFailure>` for retries. It escapes XML markup, replaces malformed UTF-8
and XML-forbidden control characters, and omits timestamps so identical
results produce identical output.

The results, the JUnit writer, the runner, property testing and the
snapshot API are compiled into the `Catch3::Catch3` library. Generator
templates and convenience macros remain in headers where their types or
call-site expansion require it.

## Build and integration

The CMake package is `Catch3`, with the targets `Catch3::Catch3` and
`Catch3::Catch3WithMain`. The library is C++17, and its headers work in C++17
and later. After installation,
consumers can use:

```cmake
find_package(Catch3 0.9 CONFIG REQUIRED)
target_link_libraries(MyTests PRIVATE Catch3::Catch3WithMain)
```

Without a build system, an installed Catch3 links by its name: the library is
`Catch3` and the one that brings `main` is `Catch3Main`, as `libCatch3.a` and
`libCatch3Main.a` (`Catch3.lib` and `Catch3Main.lib` on Windows). The released
archives and packages hold these release builds; a debug build made with
CMake is named apart, `Catch3d` and `Catch3Maind`. `Catch3Main` comes first,
since it uses `Catch3`:

```sh
c++ -std=c++17 tests.cpp -lCatch3Main -lCatch3
```

When Catch3 is installed outside the compiler's search paths, pkg-config
gives the same flags with the include and library directories:

```sh
c++ -std=c++17 tests.cpp $(pkg-config --cflags --libs catch3-with-main)
```

The pkg-config modules are `catch3` and `catch3-with-main`. CMake, Meson
and the deprecated Xmake and Premake builds make the files under the same names.

The Bazel module is `canonique_catch3`, for Bazel 8 and later. Up to 0.8.2 its
name was `progmasoft_catch3`:

```starlark
bazel_dep(name = "canonique_catch3", version = "0.9.0")
```

Its targets are `@canonique_catch3//:catch3` and
`@canonique_catch3//:catch3_main`, which brings `main`. Code that includes
the headers is C++17 or later, so a module that is not already set to it
passes `--cxxopt=-std=c++17` (`--cxxopt=/std:c++17` with MSVC, which defaults
to C++14).

The Bazel Central Registry has not accepted the module yet. Until it does, name
the archive of a release, which `bazel_dep` alone cannot find:

```starlark
archive_override(
    module_name = "canonique_catch3",
    integrity = "sha256-...",
    strip_prefix = "catch3-<version>",
    urls = ["https://github.com/Canonique/catch3/releases/download/catch3-<version>/catch3-<version>.tar.xz"],
)
```

In this repository the Bazel target is `//:catch3`; its tests are
`//tests/Progmasoft:property_tests`, and `tests/Progmasoft/BazelModule` is a
module that depends on Catch3 as a user's does. Bazel is the primary
build path; CMake and Meson are also maintained as alternate ways to build the
same engine and property tests. Their root files are `CMakeLists.txt` and
`meson.build`. `xmake.lua` and `premake5.lua` remain until Catch3 1.0.0 but are
deprecated: they are not tested, and APIs added from now on are not added to
them.
Xmake and Premake materialize the default generated configuration header,
`Progmasoft/Catch3/UserConfig.hpp`, from the checked-in template. Meson 1.1.0 or newer is required for the Clang-CL
C++17 test target.

For project history, compatibility intent, license split, and current feature
limits, read [Why Catch3?](why-catch3.md).

## Build quick start

Bazel is the primary build path:

```sh
bazel test //tests/Progmasoft:property_tests
```

The alternate project builds exercise the same property suite:

```sh
# CMake
cmake -S . -B build/cmake -DCATCH3_DEVELOPMENT_BUILD=ON -DCATCH3_BUILD_TESTING=ON
cmake --build build/cmake --target ProgmasoftSelfTest
ctest --test-dir build/cmake -R Progmasoft --output-on-failure

# Meson (Windows PowerShell; requires the Visual C++ SDK/CRT)
$env:CC = 'clang-cl'; $env:CXX = 'clang-cl'
meson setup build/meson --vsenv -Dtests=true -Dinstall=false
meson compile -C build/meson
meson test -C build/meson --print-errorlogs

# Xmake and Premake, deprecated: not tested, and without new APIs
xmake build ProgmasoftPropertyTests
premake5 vs2022
```

Premake generates projects rather than compiling directly; build the generated
solution with the corresponding host toolchain. On macOS, use
`premake5 gmake`, then build the generated makefiles with `make`. The Xmake
and Premake builds are deprecated: they are not tested, APIs added from now on
are not added to them, and they go away with Catch3 1.0.0. Meson users on
macOS can select Apple Clang with `CC=clang CXX=clang++` before configuration.

## Compatibility and licensing boundary

The test macros and the `Catch::` names stay as they are. New functionality
belongs in headers of its own under `Canonique/Catch3` and uses PascalCase C++
types and functions. Catch2-originated source files remain under BSL-1.0;
Catch3's own source files, by Progmasoft and Canonique, are under
LGPL-3.0-or-later, as their headers say. The two
areas are not relicensed as a whole. Any proposed upstream PR must be prepared
under Catch2's contribution rules as a separate contribution, rather than
reusing a source file whose license header says otherwise.
