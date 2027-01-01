// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// Catch3's micro-benchmarking: Bench, BenchGroup and BENCHMARK_CASE to run
/// benchmarks, and their parts: optimizer barriers, the clock and its
/// calibration, statistics over samples, complexity fitting, processor and
/// system counters, allocation counting, CPU pinning and the audit of the
/// environment. AllocationHooks.hpp is included apart, by a program that wants
/// its allocations counted.
#include <Canonique/Catch3/Benchmark/Affinity.hpp>
#include <Canonique/Catch3/Benchmark/Allocations.hpp>
#include <Canonique/Catch3/Benchmark/Bench.hpp>
#include <Canonique/Catch3/Benchmark/Builder.hpp>
#include <Canonique/Catch3/Benchmark/Clock.hpp>
#include <Canonique/Catch3/Benchmark/Complexity.hpp>
#include <Canonique/Catch3/Benchmark/Counters.hpp>
#include <Canonique/Catch3/Benchmark/Environment.hpp>
#include <Canonique/Catch3/Benchmark/Meter.hpp>
#include <Canonique/Catch3/Benchmark/Optimizer.hpp>
#include <Canonique/Catch3/Benchmark/Report.hpp>
#include <Canonique/Catch3/Benchmark/Stats.hpp>
