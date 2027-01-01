// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// What the command line of a test binary and its catch3.json say about
/// benchmarks. A typed option wins over what the code of a benchmark sets,
/// which wins over catch3.json, which wins over the default.

#include <chrono>
#include <cstdint>
#include <optional>

namespace Canonique::Catch3
{
    /// Which processor and system counters a run reads and shows.
    enum class BenchCounterMode : std::uint8_t
    {
        /// Read them, and show those that could be counted.
        kAuto,
        /// Read them, and show every one, with why one has no value.
        kAll,
        /// Do not read them.
        kNone,
    };

    /// How the runner writes the results of a run.
    enum class BenchReportFormat : std::uint8_t
    {
        kConsole,
        kJson,
        kMarkdown,
        kCsv,
    };

    /// What one source says about what the code of a benchmark sets too.
    /// Times and shares are already checked; empty leaves it to the others.
    struct BenchValues final
    {
        std::optional<double> precision;
        std::optional<std::chrono::nanoseconds> minimumTime;
        std::optional<std::chrono::nanoseconds> maximumTime;
        std::optional<std::chrono::nanoseconds> warmup;
        std::optional<double> confidence;
        std::optional<double> threshold;
        std::optional<BenchCounterMode> counters;
        std::optional<bool> trackAllocations;
    };

    /// The settings of the benchmarks of one process.
    struct BenchSettings final
    {
        /// From catch3.json: where Bench and BenchGroup start, so that the
        /// code of a benchmark may refine them.
        BenchValues project;
        /// Typed on the command line: they hold whatever the code says.
        BenchValues commandLine;

        // What the code of a benchmark has no say in.
        /// Whether the candidates of a group take turns.
        bool interleave = true;
        /// The CPU a measuring thread is pinned to, when it measures alone.
        std::optional<int> pinCpu;
        /// Fail a benchmark whose environment disturbs it.
        bool strict = false;
        /// Judge the budgets without failing any test.
        bool noAssert = false;
        /// Measure nothing.
        bool skip = false;
    };
} // namespace Canonique::Catch3
