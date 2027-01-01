# <a id="top"></a>Micro-benchmarking

`<Canonique/Catch3/Benchmark.hpp>` measures small pieces of code and judges the
numbers. `Bench` measures one piece of work and `BenchGroup` compares several.
Their parts can be used by themselves: barriers against the optimizer, clock
calibration, statistics over samples, complexity fitting, processor and system
counters, allocation counting, CPU pinning and an audit of the environment. The
header is not part of `<Canonique/Catch3.hpp>`, so tests that do not measure do
not compile it. The single-file distribution does not include it either.

A run returns a report and holds budgets against it. In a test binary the
runner also shows the reports after the run, and takes options for them:
[Benchmark options and reports](benchmark-reports.md#top).

The [`BENCHMARK` macros](benchmarks.md#top) are separate and unchanged.

**Contents**<br>
[A benchmark](#a-benchmark)<br>
[Comparing candidates](#comparing-candidates)<br>
[Setup, work and teardown](#setup-work-and-teardown)<br>
[Parameters and types](#parameters-and-types)<br>
[Threads](#threads)<br>
[How a run is scheduled](#how-a-run-is-scheduled)<br>
[The report](#the-report)<br>
[Budgets](#budgets)<br>
[Measuring by hand](#measuring-by-hand)<br>
[Optimizer barriers](#optimizer-barriers)<br>
[Time and calibration](#time-and-calibration)<br>
[When a result says nothing](#when-a-result-says-nothing)<br>
[Summaries and outliers](#summaries-and-outliers)<br>
[Confidence intervals](#confidence-intervals)<br>
[Comparing two sides](#comparing-two-sides)<br>
[The verdict](#the-verdict)<br>
[Signs of trouble](#signs-of-trouble)<br>
[Complexity](#complexity)<br>
[Counters](#counters)<br>
[Counting allocations](#counting-allocations)<br>
[Pinning the thread](#pinning-the-thread)<br>
[Auditing the environment](#auditing-the-environment)<br>

## A benchmark

```cpp
#include <Canonique/Catch3.hpp>
#include <Canonique/Catch3/Benchmark.hpp>

#include <chrono>
#include <numeric>
#include <vector>

namespace C3 = Canonique::Catch3;

BENCHMARK_CASE("Summing a vector", "[sum]")
{
    const std::vector<int> values(1000, 1);

    const C3::BenchReport report
        = C3::Bench("accumulate")
              .expectMaxLatency(std::chrono::microseconds(50))
              .run([&] {
                  const auto &input = C3::Opaque(values);
                  return std::accumulate(input.begin(), input.end(), 0);
              });

    const C3::BenchResult &result = report.cells.front().results.front();
    if (result.nanosecondsPerIteration)
    {
        WARN("median " << *result.nanosecondsPerIteration << " ns");
    }
}
```

`BENCHMARK_CASE(name)` and `BENCHMARK_CASE(name, tags)` are test cases with the
tag `[!benchmark]`. A run of all tests leaves them out: name one, or select its
tag. `Bench` works in any test case, and outside of one.

The work is what `run` is given. What it returns is kept from the optimizer; a
returned object is destroyed inside the timed loop. Hide inputs that the
compiler could know with `Opaque`. Build with optimization: times of an
unoptimized build say little about the code.

## Comparing candidates

```cpp
C3::BenchGroup("sum")
    .baseline("accumulate", [&] { return SumWithAccumulate(values); })
    .candidate("loop", [&] { return SumWithLoop(values); })
    .candidate("unrolled", [&] { return SumUnrolled(values); })
    .run();
```

The candidates take turns: every round runs one epoch of each, in a random
order. A change of the machine's speed then reaches all of them alike. Each
candidate is compared with the baseline by
[`CompareSamples`](#the-verdict), with `threshold()` as the smallest effect of
interest. Names are unique in a group, and there is at most one baseline.
Without a baseline there are no comparisons.

A group keeps its bodies, by copy or move. What a body refers to has to live
until `run` returns. `Bench::run` does not copy its body.

## Setup, work and teardown

A body may take a `BenchMeter` to say what is measured:

```cpp
C3::Bench("sort").run([](C3::BenchMeter &meter) {
    meter.measure(
        [] { return MakeShuffled(1000); },                  // setup
        [](std::vector<int> &data) { std::sort(data.begin(), data.end()); },
        [](std::vector<int> &data) { CheckSorted(data); }); // teardown
});
```

`setup` runs once for each iteration, before the clock starts. `work` then runs
once on each state. `teardown` and the destructors run after the clock has
stopped, the last state first. The clock is read twice for an epoch and never
paused. Teardown is optional, and so is setup: `meter.measure(work)`.

All states of an epoch exist at once, so `maximumBatch()` (4096) limits the
iterations that are found for such a body. Very short work on a state may then
be too short to time.

`meter.construct<Object>(arguments...).measure(work)` builds one `Object` for
each iteration, from copies of the arguments. The object need not be copyable
or movable.

A body is called many times, once for every epoch, and calls `measure` once
each time. What setup, work or teardown throw leaves `run`, after the states
that were built are torn down and destroyed. A teardown that throws does not
stop the others.

## Parameters and types

```cpp
C3::Bench("push_back")
    .range(8, 8 << 10)
    .types<int, std::string>()
    .run([](C3::BenchMeter &meter, auto type) {
        using Value = typename decltype(type)::type;
        const auto count = meter.argument();
        meter.measure([&] {
            std::vector<Value> values;
            for (std::int64_t i = 0; i < count; ++i)
            {
                values.push_back(Value{});
            }
            return values;
        });
    });
```

| Call | Adds the parameters |
| --- | --- |
| `range(lo, hi, multiplier = 8)` | `lo`, `lo` times the powers of `multiplier` below `hi`, and `hi`; from 0 the next is 1 |
| `denseRange(lo, hi, step = 1)` | every `step`th number from `lo` up to `hi` |
| `args({a, b})` | one set of several |
| `cartesian({{a, b}, {c, d}})` | every combination, the first axis changing slowest |

The calls add up, to at most 10000 sets. Read a parameter with
`meter.argument(index)` or all with `meter.arguments()`.

With `types<...>()` the body takes a `C3::BenchType<T>`, after the meter if it
takes one. In a group, call `types` before the candidates. Every combination of
a type, a set of parameters and a number of threads is a cell of its own, with
its own comparison.

## Threads

```cpp
std::atomic<std::uint64_t> counter{0};
C3::Bench("fetch_add")
    .threads({1, 2, 4, 8})
    .run([&] { counter.fetch_add(1, std::memory_order_relaxed); });
```

Each epoch every thread builds its states, waits for the others and then runs
its loop. No thread tears down before the last loop has ended. The body is
called on all threads at once, so it has to be safe for that, and it should
make no assertion. `meter.threadIndex()` and `meter.threadCount()` tell them
apart. If one thread throws before its loop, the others skip theirs. The
exception leaves `run`; of several, that of the lowest thread.

* The time of an iteration is the mean over the threads, and
  `threadSummaries` summarizes each thread, with its `percentile99`.
* The throughput is the iterations of all threads over the time from the first
  start to the last end.
* `scalingEfficiency` is the throughput with `T` threads over `T` times the
  throughput with 1 thread. It needs 1 among the numbers. Unlike candidates,
  numbers of threads are measured one after the other.
* Counters that a system only has for the whole process are empty with more
  than one thread.

The waiting threads spin. With more threads than processors they also yield,
and the numbers show the scheduler of the system as much as the work. On Linux
new threads inherit the affinity of the thread that calls `run`, so do not pin
it with `CpuPin` for a threaded benchmark.

## How a run is scheduled

For each cell, and each candidate in it:

1. The iterations of an epoch are found. They grow by 2 to 10 times until a
   loop takes `epochTime()`, up to 10^9. `iterations()` sets them instead.
2. `warmup()` runs rounds that are not kept.
3. Rounds of one epoch of every candidate follow, in random order, until one of
   these holds: `epochs()` of them ran; or, without `epochs()`, `maxTime()`
   passed, or 1000 rounds ran, or after at least 20 rounds and `minTime()`
   every median is as precise as `precision()` asks, looked at every 10 rounds.

| Setting | Default | Meaning |
| --- | --- | --- |
| `epochs(n)` | not set | exactly `n` rounds, whatever the times below say |
| `iterations(n)` | found | iterations of an epoch, on each thread |
| `epochTime(t)` | 1 ms, or 1000 steps of the clock | what an epoch should take |
| `warmup(t)` | 0 | rounds that are not kept |
| `minTime(t)` | 100 ms | measure at least this long |
| `maxTime(t)` | 3 s | begin no round after this long |
| `precision(f)` | 0.02 | half-width of the interval over the median; 0 asks for none |
| `confidence(c)` | 0.95 | coverage of the intervals |
| `threshold(f)` | 0.03 | smallest effect of interest |
| `seed(s)` | fixed | order of the rounds and resamples of the bootstrap |
| `maximumBatch(n)` | 4096 | limit of the iterations found for a body with states |
| `counters(on)` | on | read processor and system counters |
| `trackAllocations()` | off | count allocations |

The same seed gives the same order of the measured rounds of each cell. The
times and what follows from them, such as the iterations found and when a run
stops, differ from run to run.

## The report

A `BenchReport` has the calibration of the clock, the seed and one `BenchCell`
for each type, set of parameters and number of threads. A cell has one
`BenchResult` for each candidate; `cell.Find(name)` gets one.

* `samples` are the nanoseconds of an iteration in each epoch, with the costs of
  the clock and the empty loop [taken off](#time-and-calibration). `summary`,
  `interval` (of the median) and `diagnosis` describe them.
* `nanosecondsPerIteration` is the median. It is empty when most epochs were
  within the overhead or below the resolution of the clock, as `timeStatus`
  says. Throughput and comparisons are then empty too.
* `bytesPerSecond` and `itemsPerSecond` need `bytesPerIteration()` and
  `itemsPerIteration()`.
* `allocations` needs `trackAllocations()` or `expectZeroAllocations()`, and
  the [hooks](#counting-allocations). Only the timed loops are counted, on the
  threads that measure: not setup or teardown, and not threads that the work
  starts itself.
* `Of(counter)` gives a [counter](#counters) per iteration. It covers the timed
  loop and the two reads of the clock, and the cost of the empty loop is not
  taken off.

Every value that can be missing is an `std::optional`, and a string next to it
says why it is empty.

The report also has the `confidence` and `threshold` it was made with and the
[audit](#auditing-the-environment) of the `environment`. With
`--skip-benchmarks` it has no cells.

## Budgets

```cpp
C3::Bench("parse")
    .bytesPerIteration(input.size())
    .expectZeroAllocations()
    .expectMaxLatency(std::chrono::microseconds(2))
    .expectMinThroughput(5e8, C3::BenchUnit::kBytes)
    .run([&] { return Parse(C3::Opaque(input)); });
```

Every candidate in every cell has to keep every budget. `expectMaxLatency`
judges the median time, and `expectMinThroughput` counts iterations unless
told otherwise. `expectZeroAllocations` counts the allocations by itself.

In a test case each judgement is an assertion, reported where the budget was
asked for. A broken one fails the test case and the run goes on. A budget whose
value cannot be known fails too: allocations without the hooks or under a
sanitizer that keeps its operators, the time of work that the optimizer
removed, bytes without `bytesPerIteration()`. Outside a test case, look at
`report.Passed()` and at `budgets` of each result.

A time limit depends on the machine and the build. Leave room, and run such
tests where the machine is quiet.

## Measuring by hand

The rest of this page describes the parts on their own.

```cpp
#include <Canonique/Catch3.hpp>
#include <Canonique/Catch3/Benchmark.hpp>

#include <numeric>
#include <vector>

namespace C3 = Canonique::Catch3;

TEST_CASE("Summing a vector")
{
    C3::SteadyBenchmarkClock clock;
    const auto calibration = C3::CalibrateClock(clock);
    REQUIRE(calibration.has_value());

    const std::vector<int> values(1000, 1);
    std::vector<double> samples;
    for (int sample = 0; sample < 100; ++sample)
    {
        const auto elapsed = C3::TimeIterations(clock, 1000, [&] {
            const auto &input = C3::Opaque(values);
            C3::DoNotOptimize(
                std::accumulate(input.begin(), input.end(), 0));
        });
        samples.push_back(C3::CorrectForOverhead(elapsed, 1000,
                                                 *calibration)
                              .nanosecondsPerIteration);
    }

    const auto summary = C3::SummarizeSamples(samples);
    const auto interval = C3::BootstrapInterval(
        samples, C3::BootstrapStatistic::kMedian);
    INFO("median " << summary.median << " ns, 95% interval "
                   << interval.lower << " to " << interval.upper);
    SUCCEED();
}
```

## Optimizer barriers

The compiler may remove work whose result is not used, or do it while
compiling. These stop that. They restrict the compiler only. They do not order
memory between threads and they do not flush caches.

| Function | Effect |
| --- | --- |
| `DoNotOptimize(value)` | The value has to be produced. An object that is not `const` also counts as changed. Works for lvalues, temporaries and types that cannot be copied. |
| `ClobberMemory()` | Pending writes are done, and memory is read again afterwards. It only reaches objects that code elsewhere could know about. |
| `Opaque(value)` | Returns the value so that the compiler cannot know what it is. An lvalue comes back as a reference to the same object. A temporary is moved through. |

Use `Opaque` on the inputs and `DoNotOptimize` on the results. A bit-field has
to be copied into a variable first.

GCC and Clang use empty inline assembly, which adds no instruction of its own.
It may make the compiler keep a value in memory instead of a register. MSVC has
no inline assembly on x64, so a barrier there stores one address.

## Time and calibration

`BenchmarkClock` is the source of time. `SteadyBenchmarkClock` reads
`std::chrono::steady_clock`. A test can derive its own clock.

`TimeIterations(clock, n, work)` runs `work` `n` times and returns the elapsed
nanoseconds, including two clock reads and the loop.

`CalibrateClock(clock)` returns:

* `resolution`: the typical step the clock advances by. This is its tick, or the
  cost of reading it if that is longer.
* `measurementOverhead`: the time reported for no iterations.
* `iterationOverhead`: the time one pass of the empty loop adds.

The two costs are the smallest ones seen. It returns nothing if the clock does
not advance.

`CorrectForOverhead(elapsed, n, calibration)` takes the costs off and divides
by `n`. It never returns a negative time. `withinOverhead` means nothing was
left: the work is too cheap to tell apart from the empty loop. The time is then
0. `belowResolution` means what is left is shorter than one step of the clock:
run more iterations per sample.

## When a result says nothing

Samples are times, so smaller is better. Results carry a `status`:

| Status | Meaning |
| --- | --- |
| `kOk` | The result is meaningful. |
| `kTooFewSamples` | There are not enough samples. |
| `kNonFiniteInput` | A sample is NaN or infinite. Nothing is computed. |
| `kZeroVariance` | The samples do not vary. |
| `kInvalidArgument` | An option is out of range, or two inputs differ in length. |

A number that cannot be computed is NaN. Very large finite samples do not
overflow inside the calculations. A result that does not fit in a `double` is
infinite.

## Summaries and outliers

`SummarizeSamples` gives the minimum, maximum, mean, standard deviation (with
`n - 1`), median, quartiles, p90, p95, p99, p99.9, the median absolute
deviation (MAD) and the interquartile range (IQR).

Percentiles use linear interpolation between order statistics. This is type 7
of Hyndman and Fan, the default of R and NumPy. Percentile `p` of the sorted
values lies at position `(n - 1) * p / 100`.

With one sample the standard deviation is NaN. A high percentile needs enough
samples: below about 100 samples p99 is close to the maximum, and p99.9 needs
about 1000.

`ClassifyOutliers` needs 4 samples. It marks samples by Tukey's fences (1.5 and
3 IQR outside the quartiles) and by the modified Z score (above 3.5 in
magnitude). It removes nothing. If most samples are equal, as with a coarse
clock, the IQR is zero and every other sample is a severe outlier by Tukey's
rule.

## Confidence intervals

`BootstrapInterval` gives a BCa bootstrap interval for the mean or the median.
The options set the confidence (default 0.95), the number of resamples (default
10000, at least 100) and the seed. The same seed and samples give the same
interval, and the order of the samples does not matter. The random numbers
(`BenchmarkRandom`, SplitMix64) are the same on every platform. The last digits
of the results may still differ between math libraries.

The interval assumes independent samples. It is too narrow when samples drift
or come in bursts. With fewer than about 20 samples it covers less than it
claims. The interval of a median moves in steps, because the median of a
resample is one of the samples or the middle of two.

It needs 2 samples. Equal samples give `kZeroVariance` and an interval of zero
width, which says nothing about the spread of future runs.

## Comparing two sides

A baseline and a candidate. Positive differences mean the candidate is slower.
To compare a run with an earlier one, and to fail when it got slower, see
[Baselines](benchmark-reports.md#baselines).

| Function | Answers |
| --- | --- |
| `MannWhitneyTest` | Does one side tend to give larger samples? Exact p-value up to 50 samples a side without ties, otherwise a normal approximation with tie and continuity correction. |
| `WelchTest` | Do the means differ? Unequal variances are allowed. Timings are skewed, so it needs many samples. |
| `HodgesLehmannShift` | By how much? The median of all pairwise differences, with a percentile bootstrap interval, also relative to the baseline median. |
| `CliffsDelta` | How consistently does one side win? From -1 to 1. |

A p-value says how surprising the data is if both sides were the same. It does
not say how large the difference is. With 3 samples on each side, no two-sided
Mann-Whitney p-value is below 0.1.

Cliff's delta is named negligible below 0.147, small below 0.33, medium below
0.474 and large from there on. These limits come from the social sciences. A
large delta can belong to a tiny, very steady difference.

Degenerate cases:

* Every sample of both sides equal: Mann-Whitney gives p = 1 and
  `kZeroVariance`.
* Neither side varies: Welch's test gives no numbers. The shift is still set,
  with an interval of zero width.
* A baseline median of 0 or less: there is no relative shift.

The shift and Cliff's delta need memory for the samples only, not for every
pair. The time of an interval grows with the resamples times the samples.

## The verdict

`CompareSamples` runs all four and judges. You choose the smallest effect of
interest, `smallestEffect`, as a fraction of the baseline (default 0.03, which
is 3%). The interval of the relative shift decides:

| Verdict | When |
| --- | --- |
| `kSlower` | The whole interval is above `+smallestEffect`, and Mann-Whitney finds a difference. |
| `kFaster` | The whole interval is below `-smallestEffect`, and Mann-Whitney finds a difference. |
| `kEquivalent` | The whole interval is within `-smallestEffect` and `+smallestEffect`. |
| `kUndecided` | Anything else. More samples may settle it. |

"Mann-Whitney finds a difference" means its p-value is below
`1 - bootstrap.confidence`. A difference can be certain and still
`kEquivalent`, because it is too small to matter.

The verdict is `kUndecided` when a side has fewer than `minimumSamples`
(default 8), or a sample is not finite.

The verdict compares the two sets of samples. It cannot tell whether they were
measured fairly. Running all of one side and then all of the other lets a
change of the machine's speed look like a difference. Alternate them.

## Signs of trouble

`DiagnoseSamples` takes samples in the order measured and needs 20.

* `multimodal`: a kernel density estimate has peaks with a clear valley between
  them, each holding at least a tenth of the samples and at least 4 of them.
  Positive samples are looked at on a logarithmic scale. Set
  `options.granularity` to the smallest difference that means something, such
  as the clock resolution divided by the iterations per sample. Without it,
  samples on a coarse grid can look like several modes.
* `drifting`: the Mann-Kendall test finds a rising or falling trend (p below
  0.01), and the medians of the first and last third differ by at least 2%.

These are hints. A quiet result proves nothing. In a simulation, two equally
likely normal modes 5 standard deviations apart were found in about 9 of 10
runs with 100 samples, and in 1 of 8 with 30. Modes closer than 4 are mostly
missed.
Unimodal samples were flagged in up to 3 of 100 runs at 20 to 50 samples, and
in fewer with more. Samples that depend on each other raise both error rates.

## Complexity

`FitComplexity(sizes, times)` fits `time = constant * f(N)` by least squares
for `O(1)`, `O(log N)`, `O(N)`, `O(N log N)`, `O(N^2)` and `O(N^3)`. Each fit
has the constant, R^2 and the root mean square of the residuals. `best` is the
fit with the smallest one.

Logarithms use base 2. The logarithm of 0 or 1 is 0. A curve that is 0 at every
size is not fitted.

It needs 3 different sizes. There is no additive term, so a fixed cost shows as
a poor fit at small sizes. Over a narrow range of sizes, several curves match
about equally well; measure sizes that differ by factors of hundreds or more
before trusting the choice. R^2 is negative for a curve worse than the mean,
and NaN when all times are equal.

## Counters

`ThreadCounters` asks the processor and the operating system what a piece of
work did. It belongs to the thread that makes it.

```cpp
C3::ThreadCounters counters;
counters.Start();
Work();
const C3::CounterReadings readings = counters.Stop();

const auto &cycles = readings[C3::Counter::kCycles];
if (cycles.value)
{
    INFO("cycles " << *cycles.value);
}
else
{
    INFO("no cycles: " << C3::CounterStatusName(cycles.status));
}
if (const auto ratio = readings.InstructionsPerCycle())
{
    INFO("instructions per cycle " << *ratio);
}
```

A value is there only when it was counted. Otherwise `status` says why, and
`systemError` holds the `errno` or `GetLastError` value behind it. Nothing
throws because a system refuses.

| Status | Meaning |
| --- | --- |
| `kOk` | The value was counted. |
| `kUnsupported` | This system, or this build of it, cannot count this. |
| `kPermissionDenied` | The system refused. |
| `kNoHardwareCounter` | There is no such hardware counter, as in most virtual machines. |
| `kNotCounted` | The counter was opened but never ran while it was measured. |
| `kNotStarted` | `Stop` without `Start`. |
| `kOtherThread` | `Start` or `Stop` was called on another thread. |
| `kSystemError` | A call into the system failed. |

### What each system counts

| Counter | Linux | macOS | Windows |
| --- | --- | --- | --- |
| `kCpuTime`, nanoseconds | thread | thread | thread |
| `kCycles` | thread, user space | **process** | thread |
| `kInstructions` | thread, user space | **process** | no |
| `kBranches`, `kBranchMisses`, `kCacheMisses` | thread, user space | no | no |
| `kPageFaults` | thread | **process** | **process** |
| `kContextSwitches` | thread | **process** | no |

Each reading says whose work it counts in `scope`, and in `includesKernel`
whether it counts work of the operating system too. A value of the process
counts every thread of it, so another busy thread changes it. It cannot be
divided among the threads.

* **Linux** counts cycles, instructions, branches, branch misses and cache
  misses with `perf_event_open`, in user space only. Page faults and context
  switches come from `getrusage`, which needs no permission. A user-space
  `perf` event would report no context switches at all.
* `/proc/sys/kernel/perf_event_paranoid` above 2, and the default rules of
  many containers, refuse `perf_event_open`. The five hardware counters are
  then `kPermissionDenied` or `kUnsupported`. The others still work.
* **macOS** reads instructions and cycles with `proc_pid_rusage`, and page
  faults and context switches with `proc_pidinfo`, both without root. A machine
  that reports no cycles, as a virtual one may, gives `kNoHardwareCounter`.
* **Windows** cycles come from `QueryThreadCycleTime`. They are cycles of a
  fixed reference clock on most processors, not of the core as it runs, and
  must not be turned into time. CPU time comes from `GetThreadTimes`, which
  advances in steps of about 16 ms, so short work reads as 0. Page faults are
  those of `GetProcessMemoryInfo`.
* **Other systems** report CPU time where they have a thread clock.

### Shared hardware counters

A processor has few counters. Linux counts cycles with instructions in one
group, and branches, their misses and cache misses in another, so that the two
numbers of a ratio cover the same time. When it has to share the hardware, as
with `perf` or a watchdog running, a group is counted only part of the time.
The value is then scaled up to the whole measurement, and `countedFraction`
says how much was really counted. The smaller it is, the rougher the estimate.
A group that never ran is `kNotCounted`. Where a processor cannot count
instructions with cycles, they run apart, and `InstructionsPerCycle()` gives
nothing when their shares differ.

A cache miss is what the processor calls one, usually a miss of the last level
cache. On processors with two kinds of cores, the hardware counters follow one
kind: pin the thread to such a core.

`Start` and `Stop` make system calls. Measure many iterations at once, not one.

## Counting allocations

Allocations are seen through the global `operator new` and `operator delete`.
Replacing them changes the whole program, so the library never does it by
itself. Ask for it in **exactly one** source file of the program:

```cpp
#include <Canonique/Catch3/Benchmark/AllocationHooks.hpp>

CATCH3_DEFINE_ALLOCATION_HOOKS();
```

Then count inside a scope:

```cpp
#include <Canonique/Catch3/Benchmark/Allocations.hpp>

std::optional<C3::AllocationCounts> counts;
{
    const C3::AllocationScope scope;
    Work();
    counts = scope.Counts();
}
REQUIRE(counts.has_value());
CHECK(counts->allocations == 0);
```

Take the counts before an assertion, since assertions allocate too.

| Member | Counts |
| --- | --- |
| `allocations` | calls of `operator new` that returned memory |
| `frees` | calls of `operator delete` with a pointer that is not null |
| `bytes` | the sizes asked for, summed |
| `peakLiveBytes` | the most held at once: allocated minus freed since the scope began |

Divide by the number of iterations for allocations and bytes per operation.

* `Counts()` returns nothing when the program has no hooks. That is not the
  same as no allocation. `AllocationHooksInstalled()` asks the same question.
* The counts are those of one thread. Memory that another thread frees counts
  as freed there and stays live here.
* The peak uses the sizes the allocator really handed out, which may exceed the
  sizes asked for. It is empty where the allocator cannot tell them, and while
  a scope inside this one is open.
* Only `operator new` and `operator delete` are seen. `malloc`, `mmap` and
  custom pools are not.
* The compiler may remove a `new` whose result is not used, with its `delete`.
  Pass the pointer to `DoNotOptimize`.
* Scopes may nest. They end in the reverse order, on the thread that made them.
* Without a scope the hooks add two cheap checks to each call.
  Without the hooks nothing changes at all.
* Do not use the macro in a program that replaces `operator new` itself.
* Under the address sanitizer the hooks take the place of its operators, which
  then no longer report memory freed with the wrong form of `delete`. The thread
  and memory sanitizers of Clang let nobody replace theirs: there the macro
  defines nothing, and `Counts()` returns nothing.
* The debug library of MSVC allocates a few bytes more for each container, and
  they are counted.
* On Windows a DLL has operators of its own, which the hooks of the program do
  not see.

## Pinning the thread

```cpp
{
    const C3::CpuPin pin(2);
    if (pin.Status() != C3::PinStatus::kOk)
    {
        WARN("not pinned: " << C3::PinStatusName(pin.Status()));
    }
    Measure();
} // The thread may run where it could before.
```

`CpuPin` uses `sched_setaffinity` on Linux and `SetThreadAffinityMask` on
Windows, where the number is that of a CPU within the processor group of the
thread. macOS has no way to pin a thread, and the status is `kUnsupported`.
Pinning keeps the thread on one CPU. It does not keep other work off it.

## Auditing the environment

`AuditEnvironment()` returns one finding for each condition below. It prints
nothing and changes nothing. A finding has a `verdict` and a short `detail`.
`kOk` and `kWarning` say what was read. `kUnknown` means that it could not be
read, not that it is fine.

| Check | Warns when | Unknown when |
| --- | --- | --- |
| `kOptimization` | the code was not optimized | MSVC without its debug runtime |
| `kAssertions` | `NDEBUG` is not defined | |
| `kSanitizer` | address, thread or memory sanitizer | an unknown compiler |
| `kUndefinedBehaviorSanitizer` | built with it | GCC, which does not say |
| `kCoverage` | coverage or profile instrumentation | Windows and macOS, unless Clang names it |
| `kFrequencyGovernor` | a CPU of the thread is not on `performance` | not Linux, or no file |
| `kSimultaneousMultithreading` | it is on | not Linux, or no file |
| `kTurbo` | turbo or boost is on | not Linux, or no file |
| `kPinning` | the thread may run on several CPUs | macOS, or the system refused |

The build checks describe the file that calls `AuditEnvironment`, not the other
files of the program and not the library. Call it from the file that holds the
measured code, after pinning.

The governor, multithreading and turbo are read from
`/sys/devices/system/cpu`. A container may not show these files, and a virtual
machine does not show the settings of its host.

---

[Home](Readme.md#top)
