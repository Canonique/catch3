# <a id="top"></a>Benchmark options and reports

A test binary takes options for the [`Bench` and
`BenchGroup`](micro-benchmarking.md#top) benchmarks in it, and writes what they
found as a table, as JSON, as Markdown or as CSV.

**Contents**<br>
[Options](#options)<br>
[Which setting wins](#which-setting-wins)<br>
[What the switches do](#what-the-switches-do)<br>
[Formats](#formats)<br>
[The JSON format](#the-json-format)<br>
[The Markdown table](#the-markdown-table)<br>
[The CSV columns](#the-csv-columns)<br>

## Options

Each option is also a key of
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

Numbers are digits with at most one point: no sign, no exponent. A `--bench`
option given twice is an error, and so is `--bench` with
`--skip-benchmarks`. In `catch3.json` a switch takes `true`, a number is a JSON
number, `bench-pin-cpu` is a whole number and `bench-interleave`,
`bench-counters` and `bench-format` are strings.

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

## Formats

The report covers the runs of `Bench` and `BenchGroup`. Of a test that ran more
than once, by a retry or `--repeat`, the last attempt counts. The results of
`BENCHMARK` blocks are in the runner's `--json=FILE` report, not here.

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
  "catch3": "0.8.2",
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
| `benchmarks` | one object for each run of a `Bench` or `BenchGroup` |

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
(type, parameters, threads), bytes and items per second, the comparison,
allocations, counters, scaling and budgets. `--bench-counters=auto` shows the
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
relative_upper, p_value, effect_size, comparison_reason, budgets
```

Numbers have every digit they have in JSON. `arguments` are separated by `;`,
and `budgets` is `failed` when any failed, otherwise `unknown` when any is,
otherwise `passed`, and empty without budgets. Control characters other than
tab and line ends become U+FFFD. The findings of the audit are not in CSV.

---

[Home](Readme.md#top)
