// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// How the runner and its workers carry the benchmarks' options to Bench and
/// BenchGroup, and their results back to standard output.

#include <Canonique/Catch3/Benchmark/Settings.hpp>
#include <cstdio>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "../../Progmasoft/Runner/Expected.hpp"
#include "../../Progmasoft/Runner/Json.hpp"

namespace Progmasoft::Catch3
{
    struct RunResult;
} // namespace Progmasoft::Catch3

namespace Progmasoft::Catch3::Runner
{
    struct Options;
} // namespace Progmasoft::Catch3::Runner

namespace Canonique::Catch3::Runner
{
    /// What the --bench options say.
    struct BenchRunOptions final
    {
        /// --bench: run the benchmarks and nothing else.
        bool only = false;
        BenchReportFormat format = BenchReportFormat::kConsole;
        /// `settings.skip` is not kept here; Options::skipBenchmarks is it.
        BenchSettings settings;
        /// The arguments behind `settings`, as a worker is given them: those
        /// of the command line, and those of catch3.json, which follow the
        /// hidden --catch3-project.
        std::vector<std::string> forwarded;
        std::vector<std::string> forwardedProject;
        /// Whether the arguments being read are those of catch3.json.
        bool readingProject = false;
    };

    /// What holds only once the command line and catch3.json are both read:
    /// that the times fit each other and that the CPU to pin to is there. Also
    /// lets --bench choose its tests and run them one at a time.
    [[nodiscard]] Progmasoft::Catch3::Runner::Status
    FinishBenchOptions(Progmasoft::Catch3::Runner::Options &options);

    /// While it lives, the benchmarks of this process follow `options` and
    /// send each report to `send` as a "bench-report" message.
    class BenchConnection final
    {
    public:
        BenchConnection(
            const Progmasoft::Catch3::Runner::Options &options,
            std::function<void(const Progmasoft::Catch3::Runner::JsonValue &)>
                send);
        BenchConnection(const BenchConnection &) = delete;
        BenchConnection &
        operator=(const BenchConnection &) = delete;
        BenchConnection(BenchConnection &&) = delete;
        BenchConnection &
        operator=(BenchConnection &&) = delete;
        // NOLINTNEXTLINE(performance-trivially-destructible)
        ~BenchConnection();
    };

    /// The report of the benchmarks of a run. With a machine-readable format
    /// it keeps standard output to itself for as long as it lives: whatever
    /// else the process writes there goes to standard error.
    class BenchOutput final
    {
    public:
        explicit BenchOutput(
            const Progmasoft::Catch3::Runner::Options &options);
        BenchOutput(const BenchOutput &) = delete;
        BenchOutput &
        operator=(const BenchOutput &) = delete;
        BenchOutput(BenchOutput &&) = delete;
        BenchOutput &
        operator=(BenchOutput &&) = delete;
        ~BenchOutput();

        /// Write the report of the run: a table to `console`, or the document
        /// to standard output. Of a test that ran more than once, the last
        /// attempt counts.
        void
        Report(const Progmasoft::Catch3::RunResult &run, std::FILE *console);

        /// Whether all of the report could be written.
        [[nodiscard]] bool
        Ok() const noexcept
        {
            return ok_;
        }

    private:
        const Progmasoft::Catch3::Runner::Options &options_;
        /// The real standard output, while it is reserved; else -1.
        int saved_ = -1;
        bool ok_ = true;
    };
} // namespace Canonique::Catch3::Runner
