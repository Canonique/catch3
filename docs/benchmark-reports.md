# <a id="top"></a>Benchmark options and reports

A test binary takes options for the [`Bench` and
`BenchGroup`](micro-benchmarking.md#top) benchmarks in it, and writes what they
found as a table, as JSON, as Markdown or as CSV. It can measure each
benchmark in several processes, compare a run with an earlier one and fail when
a benchmark got slower.

**Contents**<br>
[Options](#options)<br>
[Which setting wins](#which-setting-wins)<br>
[What the switches do](#what-the-switches-do)<br>
[Several processes](#several-processes)<br>
[Baselines](#baselines)<br>
[The regression gate](#the-regression-gate)<br>
[History](#history)<br>
[Formats](#formats)<br>
[The JSON format](#the-json-format)<br>
[The Markdown table](#the-markdown-table)<br>
[The CSV columns](#the-csv-columns)<br>

## Options

Each option except `--bench-baseline` is also a key of
[`catch3.json`](progmasoft-runner.md#project-configuration), spelled without
the dashes.

| Option | Value | Without it |
| --- | --- | --- |
| `--bench` | | every selected test runs |
| `--skip-benchmarks` | | benchmarks are measured |
| `--bench-precision=PCT` | above 0, at most 100 | 2 |
| `--bench-min-time=SEC` | 0.000000001 to 3600 | 0.1 |
| `--bench-max-time=SEC` | 0.000000001 to 3600 | 3 |
| `--bench-warmup=SEC` | 0 to 3600 | 0 |
| `--bench-interleave=on\|off` | | `on` |
| `--bench-pin-cpu=N` | 0 to 65535, and usable here | not pinned |
| `--bench-counters=auto\|all\|none` | | `auto` |
| `--bench-alloc` | | not tracked |
| `--bench-strict` | | findings are only listed |
| `--bench-no-assert` | | budgets are judged |
| `--bench-threshold=PCT` | above 0, at most 100 | 3 |
| `--bench-confidence=X` | above 0, below 1 | 0.95 |
| `--bench-format=FORMAT` | `console`, `json`, `markdown`, `csv` | `console` |
| `--bench-processes=N` | 1 to 64 | 1 |
| `--bench-baseline=WHAT` | `save:NAME`, `compare:NAME` or a file | no comparison |

Numbers are digits with at most one point: no sign, no exponent. A `--bench`
option given twice is an error, and so is `--bench` with
`--skip-benchmarks`. In `catch3.json` a switch takes `true`, a number is a JSON
number, `bench-pin-cpu` is a whole number and `bench-interleave`,
`bench-counters` and `bench-format` are strings. `bench-processes` is a whole
number.

These options do not change the [`BENCHMARK` macros](benchmarks.md#top), which
have their own `--benchmark-*` options. Only `--bench`, which chooses tests,
and `--skip-benchmarks` cover both.

## Which setting wins

1. The command line.
2. What the code of a benchmark sets, such as `.precision(0.01)` or
   `.maxTime(...)`.
3. `catch3.json`.
4. The default.

A typed option holds for every benchmark of the run, so `--bench-max-time=1`
on a CI machine bounds them all. A key of `catch3.json` is a default of the
project, which the code of one benchmark may refine. This is so for the
precision, the shortest and the longest time, the warm-up, the confidence, the
threshold, the counters and the tracking of allocations.

`--bench-precision=1` is `precision(0.01)`, and `--bench-alloc` is
`trackAllocations()`. `--bench-counters=none` reads no counters even for a
benchmark with `counters(true)`, and `auto` and `all` read them even for one
with `counters(false)`. The key `bench-counters` is only where the code starts
from.

No option speaks of `.epochs(n)` or `.iterations(n)`, so what the code sets
there stays. A benchmark with `epochs()` measures that many, whatever the times
and the precision say.

When the shortest time ends up above the longest and the two come from
different sources, the higher source wins. With `--bench-max-time=1`, a
benchmark with `minTime(std::chrono::seconds(5))` stops after one second. With
`--bench-min-time=5` every benchmark runs for five, whatever its `maxTime()`
or the default of 3 s says. Two options, or two keys of `catch3.json`, that
cross are an error. Where the code sets both, the longest time ends the run.

`--bench-interleave`, `--bench-pin-cpu`, `--bench-strict` and
`--bench-no-assert` have no counterpart in code and hold for every benchmark of
the run.

## What the switches do

`--bench` runs the test cases tagged `[!benchmark]`, which `BENCHMARK_CASE`
adds, hidden ones included. Test specs narrow them further. They run one at a
time, so that they do not disturb each other, unless `--jobs` names a number.

`--skip-benchmarks` measures nothing: `run()` returns a report without cells
and holds no budget, and `BENCHMARK` blocks do not run. The test cases
themselves still run. `--bench` on the command line wins over a
`skip-benchmarks` of `catch3.json`, and the other way round.

`--bench-interleave=off` measures the candidates of a group one after the
other instead of in
[shuffled rounds](micro-benchmarking.md#how-a-run-is-scheduled).
The drift of the machine then counts against whichever ran during it.

`--bench-pin-cpu=N` [pins](micro-benchmarking.md#pinning-the-thread) the thread
while it calibrates and measures. Benchmarks with `threads()` are not pinned,
because their threads would all inherit the one CPU. A CPU that the process may
not use is an error. Where a system cannot pin at all, as macOS, the run goes
on and the audit says that it is not pinned. It says so too for a benchmark
with `threads()`, and `--bench-strict` then fails it.

`--bench-strict` fails a benchmark's test case when the
[audit](micro-benchmarking.md#auditing-the-environment) warns about anything.
What the audit cannot read does not fail. Expect this on a machine that was not
set up for measuring: simultaneous multithreading, turbo, a power-saving
governor, no pinning and an unoptimized build all warn.

`--bench-no-assert` fails no test for a
[budget](micro-benchmarking.md#budgets). The reports still say which were kept.

## Several processes

Where a program's code and data lie in memory changes how fast it runs, and it
changes from one process to the next. One process measures one such layout,
however long it measures. `--bench-processes=N` runs each test with benchmarks
in N fresh processes, one after the other, and puts their samples together. Use
5 or more to let chance even out. Each process calibrates and measures as a
single run does, so the run takes about N times as long.

A test tagged `[!benchmark]` runs N times. The runner learns that another test
has benchmarks only when it has run, so such a test runs once more: once to
find out, and then the N processes that are counted.

| When | What happens |
| --- | --- |
| a process fails, crashes, times out or skips | no further process is started |
| a process fails | the test fails; it is not retried and is not flaky |
| `--in-process`, `--break` or `--repeat` is also typed | an error |
| `catch3.json` says `bench-processes`, and one of those three is typed | one process |

A retry would keep only the processes that happened to pass, and their numbers
would not be those of the benchmark.

The pooled results are computed like this:

| Number | How |
| --- | --- |
| time, summary, throughput | over all samples of all processes |
| throughput with `threads()` | the median of the processes |
| interval of the median | a bootstrap that draws processes first, then samples of each |
| comparison in a group or with a baseline | the same two steps for the interval of the shift |
| `drifting` | true when any process drifted |
| allocations, counters | the mean over the processes, weighted by what each measured |
| instructions per cycle, per-thread summaries | the median of the processes |
| budgets | the worst of the processes |
| `iterations` and `stopReason` | those of the first process; each process calibrates for itself |

The interval is wide when the processes disagree, even if each of them was
steady. A comparison is `slower` only when the Mann-Whitney test finds a
difference between the pooled samples and the whole interval, which counts how
the processes differ, is above the threshold.

The reports say how many processes there were. The table and the Markdown have
a column `Process medians` with the lowest and the highest median and the
number of processes, as `101 ns - 104 ns (5)`.

## Baselines

A baseline is the results of an earlier run, to compare a run with.

```sh
tests --bench --bench-processes=5 --bench-baseline=save:main
# change the code, build again
tests --bench --bench-processes=5 --bench-baseline=compare:main
```

| Value | What it does |
| --- | --- |
| `save:NAME` | keeps the results of this run as NAME |
| `compare:NAME` | compares this run with the results kept as NAME |
| a file | compares this run with a report in that file |

The file of `compare` or of a path is read before any test runs. One that is
missing, damaged, too large or written by a newer Catch3 stops the run with a
message.

`save:NAME` writes `<binary>.NAME.baseline.json` into the history directory:
`.catch3` beside the binary, or what `--history` or `CATCH3_HISTORY` names.
`--no-history` does not stop it, since you asked for the file. A NAME is up to
64 letters, digits, `-`, `_` and `.`, with no `.` at either end, no `..` and
no device name of Windows such as `NUL`. Saving replaces the file in one step.

The file holds what this run measured and nothing else. Nothing is saved when a
test failed, when a report could not be read, when no benchmark has a result,
or in a run of one shard of several.

A file of `--bench-format=json` is a baseline too:

```sh
tests --bench --bench-format=json > before.json
tests --bench --bench-baseline=before.json
```

A report needs the samples of each result to be compared with. A report without
`sampleNanoseconds`, as an earlier build wrote it, is an error that says so. A
file is read as untrusted input. It may be 64 MiB, with 10000 results, 100000
samples for a result and 2000000 in all, and every number in it has to be
finite.

Results are matched by test, benchmark, type, arguments, threads and
candidate. A result that only one side has is named and does not fail.

The single-file distribution has no benchmark engine. There
`--bench-baseline` and `--bench-processes` above 1 are errors.

## The regression gate

With a baseline, every result gets the verdict of
[the engine's comparison](micro-benchmarking.md#the-verdict): `faster`,
`slower`, `equivalent` or `undecided`. `--bench-threshold` is the smallest
difference that counts and `--bench-confidence` the confidence of the interval.
Both are those of the current run.

Only `slower` fails the run. The exit code is then 42, as for a failed test.
The tests themselves keep their outcomes: their assertions held. A `slower`
result in a [quarantined](progmasoft-runner.md#history-quarantine-and-analytics)
test is named but fails nothing, unless `--quarantine=report`.

| Exit code | When |
| --- | --- |
| 42 | a benchmark is slower, or a test failed |
| 1 | the baseline could not be read, or could not be saved |

The other reports of the runner say why the run failed:

| Report | What it has |
| --- | --- |
| `--junit=FILE` | a `<failure type="benchmark-regression">` in the test case, with a line for each slower result, counted in `failures` |
| `--json=FILE` | `benchmarkRegressions`: the lines in the test, and the number of such tests in `summary` |

Neither changes without a baseline. `--trace` is a timeline and says nothing of
the gate.

Numbers of two different machines do not compare. The reports warn when the
processor, the number of hardware threads, the system, the architecture, the
compiler, the build type or the version of Catch3 differs, and when one side
or both were measured in one process. A warning fails nothing.

A gate is only as good as the machine. Measure both sides on the same quiet
machine, with `--bench-processes=5` or more: with one process, the same program
can come out as slower than itself. A shared CI runner can differ from one run to
the next by more than the threshold.

## History

Each run that measures adds the time of up to 256 results to its record in the
[history](progmasoft-runner.md#history-quarantine-and-analytics): the name, the
median in nanoseconds, the number of samples and of processes. The record has
the commit when the sources are in a Git repository. The history keeps the
last 100 runs. `--no-history` adds nothing. The history is for your own tools;
the gate compares with baselines only.

## Formats

The report covers the runs of `Bench` and `BenchGroup`. Of a test that ran more
than once, by a retry or `--repeat`, the last attempt counts; with
`--bench-processes`, every process does. The results of `BENCHMARK` blocks are
in the runner's `--json=FILE` report, not here.

With `console`, a table follows the run whenever a benchmark ran. With `-q`
it does so only if `--bench` was given, on the command line or in
`catch3.json`. `--bench-counters=none` leaves the counter columns out; the key
`bench-counters` does not hide what the code of a benchmark counts.

With `json`,
`markdown` and `csv`, standard output holds the document and nothing else,
written when the run ends; the rest of the console report, and whatever tests
print, goes to standard error. Keep the two apart:

```sh
tests --bench --bench-format=markdown > results.md
```

A value that is not known is absent, never 0. The tables put `n/a (1)` in its
place and give the reason below, CSV leaves the field empty and has a column
for the reason, and JSON has no member and one with the reason. A `-` in a
table means that nothing was asked for.

A console table, with `--bench-counters=none`:

```text
benchmarks:
  Benchmark              Time/op              95% CI  Ops/s  vs baseline
  Find / linear           412 ns    409 ns .. 415 ns  2.43M  baseline
  Find / binary          31.5 ns  31.3 ns .. 31.8 ns  31.7M  faster (-92.4%)
```

## The JSON format

```json
{
  "format": "catch3-bench",
  "version": 1,
  "catch3": "0.9.0",
  "binary": "tests",
  "benchmarks": [
    {
      "test": "Searching", "name": "Find", "seed": "18965975951487810",
      "confidence": 0.95, "threshold": 0.03,
      "clock": { "resolutionNanoseconds": 20,
                 "measurementOverheadNanoseconds": 19,
                 "iterationOverheadNanoseconds": 0.31 },
      "environment": [ { "check": "turbo", "verdict": "warning",
                         "detail": "turbo is on, ..." } ],
      "cells": [ { "arguments": [1024], "epochs": 40,
                   "stopReason": "precision",
                   "results": [ { "name": "linear", "baseline": true,
                                  "nanosecondsPerIteration": 412.5 } ] } ]
    }
  ]
}
```

The example leaves members out. Text is UTF-8; a byte of a name that is not
becomes U+FFFD. A later version changes `version` when it changes the meaning
of a member or removes one; new members alone do not.

The document:

| Member | |
| --- | --- |
| `format` | always `catch3-bench` |
| `version` | 1 |
| `catch3` | the version of Catch3 |
| `binary` | the name of the test binary |
| `commit` | the commit of the sources; absent when there is none |
| `processes` | what `--bench-processes` asked for, 1 without it |
| `platform` | `system`, `architecture`, `processor`, `threads`, `compiler`, `build` |
| `baselineRun` | with a baseline: see below |
| `benchmarks` | one object for each run of a `Bench` or `BenchGroup` |

`baselineRun` of the document:

| Member | |
| --- | --- |
| `source` | the NAME or the file |
| `commit` | the commit of the baseline, when it has one |
| `compared` | how many results were compared |
| `regressions` | the names of the slower results that fail the run |
| `quarantined` | those in quarantine; absent when there are none |
| `onlyCurrent`, `onlyBaseline` | the results that one side alone has |
| `warnings` | why the numbers may not compare |

A benchmark:

| Member | |
| --- | --- |
| `test` | the name of the test case |
| `name` | the name of the `Bench` or `BenchGroup` |
| `seed` | the seed, as a string, since it has 64 bits |
| `confidence` | of the intervals, between 0 and 1 |
| `threshold` | the smallest difference that counts, 0.03 for 3% |
| `clock` | `resolutionNanoseconds`, `measurementOverheadNanoseconds`, `iterationOverheadNanoseconds` |
| `environment` | the audit: `check`, `verdict` (`ok`, `warning`, `unknown`) and `detail` |
| `processes` | the number of processes that were pooled; absent for one run |
| `cells` | one for each type, set of parameters and number of threads |

A cell:

| Member | |
| --- | --- |
| `type` | the type of `types()`; absent without |
| `arguments` | the parameters, empty without |
| `threads` | the number of `threads()`; absent without |
| `epochs` | measured epochs of each candidate |
| `stopReason` | `epochs`, `precision`, `min-time`, `max-time`, `max-epochs` |
| `results` | one for each candidate |

A result:

| Member | |
| --- | --- |
| `name`, `baseline` | the candidate, and whether the others are compared with it |
| `iterations` | of one epoch on one thread |
| `totalIterations` | of all epochs and threads |
| `samples` | the number of measured epochs |
| `sampleNanoseconds` | the time per iteration of each sample, process by process |
| `processes`, `processSamples`, `processMedians` | when pooled: how many processes, and of each its number of samples and its median |
| `baselineRun` | with a baseline: `verdict`, `reason`, `nanosecondsPerIteration` of the baseline, `relativeChange`, `relativeLower`, `relativeUpper`, `shiftNanoseconds`, `pValue`, `cliffsDelta`, `effectSize`, `processes` of the baseline |
| `timeStatus` | `ok`, `within-overhead` or `below-resolution` |
| `timeReason` | why there is no time, when the status is not `ok` |
| `epochsWithinOverhead`, `epochsBelowResolution` | how many epochs were |
| `nanosecondsPerIteration` | the median |
| `interval` | `lower` and `upper` of the median, in nanoseconds |
| `intervalReason` | why there is no interval |
| `summary` | `minimum`, `lowerQuartile`, `median`, `upperQuartile`, `p90`, `p95`, `p99`, `p999`, `maximum`, `mean`, `standardDeviation`, `medianAbsoluteDeviation`, `interquartileRange` |
| `diagnosis` | `multimodal`, `modes`, `drifting`, `driftPValue`, `driftRelativeChange` |
| `diagnosisReason` | why there is no diagnosis |
| `iterationsPerSecond`, `bytesPerSecond`, `itemsPerSecond` | throughput; the last two need the amount of an iteration |
| `throughputReason` | why there is no throughput |
| `allocations` | `count`, `perIteration`, `freesPerIteration`, `bytesPerIteration`, `peakLiveBytes` |
| `allocationsReason` | why there are none |
| `counters` | all eight: `name`, `scope` (`thread`, `process`), and either `perIteration`, `includesKernel`, `countedFraction`, `countedLoops`, or `reason` |
| `instructionsPerCycle` | when both were counted |
| `threadSummaries` | with threads, a `summary` for each |
| `scalingEfficiency`, `scalingReason` | 1 is perfect scaling |
| `comparison` | `verdict` (`faster`, `slower`, `equivalent`, `undecided`), `reason`, `relativeChange`, `relativeLower`, `relativeUpper`, `shiftNanoseconds`, `pValue` (Mann-Whitney), `welchPValue`, `cliffsDelta`, `effectSize` |
| `comparisonReason` | why there is no comparison |
| `budgets` | `kind` (`zero-allocations`, `max-latency`, `min-throughput`), `limit` (nanoseconds or per second), `unit`, `status` (`passed`, `failed`, `unknown`), `actual`, `reason`, `file`, `line` |

Statistics of [times that say
nothing](micro-benchmarking.md#when-a-result-says-nothing) are left out:
`interval`, `summary` and `diagnosis` need a `timeStatus` of `ok`.

## The Markdown table

```text
| Benchmark | Time/op | 95% CI | Ops/s | vs baseline |
| --- | ---: | ---: | ---: | --- |
| Find / linear | 412 ns | 409 ns .. 415 ns | 2.43M | baseline |
| Find / binary | 31.5 ns | 31.3 ns .. 31.8 ns | 31.7M | faster (-92.4%) |
```

A benchmark is named by its test case, its name and the candidate, each only
when it differs. Columns appear when a result has something to show: the case
(type, parameters, threads), the medians of the processes, bytes and items per
second, the comparison in a group (`vs baseline`), the comparison with a saved
run (`vs saved run`), allocations, counters, scaling and budgets. Below the
table are the baseline that was compared with, the results that only it has,
and its warnings. `--bench-counters=auto` shows the
counters that counted something, `all` shows all eight with the reason of each
missing one. Times and rates are rounded to about three digits; the warnings of
the audit follow the table.

## The CSV columns

CSV follows RFC 4180, with CRLF line ends. There is a line for each result, and
the columns are the same for every run:

```text
test, benchmark, candidate, baseline, type, arguments, threads, epochs,
stop_reason, iterations, total_iterations, samples, time_status, time_reason,
ns_per_iteration, interval_lower_ns, interval_upper_ns, confidence,
iterations_per_second, bytes_per_second, items_per_second, throughput_reason,
allocations_per_iteration, frees_per_iteration,
bytes_allocated_per_iteration, peak_live_bytes, allocations_reason,
cpu_time_ns, cycles, instructions, branches, branch_misses, cache_misses,
page_faults, context_switches, counters_reason, instructions_per_cycle,
scaling_efficiency, scaling_reason, verdict, relative_change, relative_lower,
relative_upper, p_value, effect_size, comparison_reason, budgets,
processes, process_median_min_ns, process_median_max_ns, saved_verdict,
saved_ns_per_iteration, saved_relative_change, saved_relative_lower,
saved_relative_upper, saved_p_value, saved_effect_size, saved_reason
```

`verdict` to `comparison_reason` compare the candidates of a group. The
`saved_` columns compare with a baseline and are empty without one. Results
that only the baseline has are not lines of CSV; standard error names them.

Numbers have every digit they have in JSON. `arguments` are separated by `;`,
and `budgets` is `failed` when any failed, otherwise `unknown` when any is,
otherwise `passed`, and empty without budgets. Control characters other than
tab and line ends become U+FFFD. The findings of the audit are not in CSV.

---

[Home](Readme.md#top)
