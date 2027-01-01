// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// How the runner and its workers carry the benchmarks' options to Bench and
/// BenchGroup, and their results back to standard output.

#include <Canonique/Catch3/Benchmark/Settings.hpp>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../../Progmasoft/Runner/Expected.hpp"
#include "../../Progmasoft/Runner/History.hpp"
#include "../../Progmasoft/Runner/Json.hpp"
#include "BenchmarkBaseline.hpp"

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
        /// --bench-processes: the processes each benchmark runs in. Only the
        /// runner reads it; a worker is not told.
        std::size_t processes = 1;
        /// Whether the command line said so. A catch3.json gives way to it,
        /// and to --in-process and --repeat.
        bool processesTyped = false;
        /// --bench-baseline, which is of one run and so not a key of
        /// catch3.json.
        BenchBaselineRequest baseline;
    };

    /// What holds only once the command line and catch3.json are both read:
    /// that the times fit each other and that the CPU to pin to is there. Also
    /// lets --bench choose its tests and run them one at a time.
    [[nodiscard]] Progmasoft::Catch3::Runner::Status
    FinishBenchOptions(Progmasoft::Catch3::Runner::Options &options);

    /// What --bench-baseline asked for, made ready before anything runs.
    struct BenchGate final
    {
        BenchBaselineRequest request;
        /// The file to save to, or that was compared with.
        std::filesystem::path file;
        /// The baseline to compare with.
        std::optional<BenchMeasurements> baseline;
    };

    /// Read the baseline that is to be compared with, so that one that cannot
    /// be read stops the run before it measures. Baselines of a NAME are below
    /// `directory`, each test binary its own.
    [[nodiscard]] Progmasoft::Catch3::Runner::Expected<BenchGate>
    PrepareBenchGate(const Progmasoft::Catch3::Runner::Options &options,
                     const std::filesystem::path &directory,
                     std::string_view binary);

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

        /// What to do with the results besides reporting them, and the commit
        /// they are of, which may be empty.
        void
        Use(BenchGate gate, std::string commit);

        /// Write the report of the run: a table to `console`, or the document
        /// to standard output. Of a test that ran more than once, the last
        /// attempt counts, or with --bench-processes every process.
        void
        Report(const Progmasoft::Catch3::RunResult &run, std::FILE *console);

        /// Whether a benchmark is slower than in the baseline.
        [[nodiscard]] bool
        Regressed() const noexcept
        {
            return regressed_;
        }

        /// Say in the results of `run` which of their benchmarks are slower,
        /// for the reports that are written after this one.
        void
        Mark(Progmasoft::Catch3::RunResult &run) const;

        /// The results, in short, for the history.
        [[nodiscard]] const std::vector<
            Progmasoft::Catch3::Runner::BenchTimeRecord> &
        History() const noexcept
        {
            return history_;
        }

        /// Whether all of the report could be written.
        [[nodiscard]] bool
        Ok() const noexcept
        {
            return ok_;
        }

    private:
        void
        Save(const Progmasoft::Catch3::RunResult &run,
             const Progmasoft::Catch3::Runner::JsonValue &document,
             std::size_t broken,
             std::FILE *console);

        const Progmasoft::Catch3::Runner::Options &options_;
        /// The real standard output, while it is reserved; else -1.
        int saved_ = -1;
        bool ok_ = true;
        BenchGate gate_;
        std::string commit_;
        bool regressed_ = false;
        /// The lines of the slower results, by test.
        std::map<std::string, std::vector<std::string>> slower_;
        std::vector<Progmasoft::Catch3::Runner::BenchTimeRecord> history_;
    };
} // namespace Canonique::Catch3::Runner
