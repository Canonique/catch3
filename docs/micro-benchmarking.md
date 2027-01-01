# <a id="top"></a>Micro-benchmarking building blocks

`<Canonique/Catch3/Benchmark.hpp>` holds the parts needed to measure small
pieces of code and to judge the numbers: barriers against the optimizer, clock
calibration, statistics over samples, complexity fitting, processor and system
counters, allocation counting, CPU pinning and an audit of the environment. It
does not run benchmarks for you. You collect the samples and call these
functions. The header is not part of `<Canonique/Catch3.hpp>`, so tests that do
not measure do not compile it. The single-file distribution does not include it
either.

The [`BENCHMARK` macros](benchmarks.md#top) are separate and unchanged.

**Contents**<br>
[An example](#an-example)<br>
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

## An example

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

Build with optimization. Times of an unoptimized build say little about the
code.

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
