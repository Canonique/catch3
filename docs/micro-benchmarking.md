<a id="top"></a>

# Micro-benchmarking building blocks

`<Canonique/Catch3/Benchmark.hpp>` holds the parts needed to measure small
pieces of code and to judge the numbers: barriers against the optimizer, clock
calibration, statistics over samples, and complexity fitting. It does not run
benchmarks for you. You collect the samples and call these functions. The
header is not part of `<Canonique/Catch3.hpp>`, so tests that do not measure do
not compile it. The single-file distribution does not include it either.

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


---

[Home](Readme.md#top)
