// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The single-file distribution has the runner but not the benchmark engine, so
// what calls into the engine is left out there.

#include <Canonique/Catch3/Detail/PathText.hpp>
#include <Progmasoft/Catch3/Results.hpp>
#include <algorithm>
#include <cstddef>
#include <iostream>
#include <iterator>
#include <set>
#include <system_error>
#include <utility>

#include "../../Progmasoft/Runner/Options.hpp"
#include "../../Progmasoft/Runner/Protocol.hpp"
#include "BenchmarkReport.hpp"
#include "BenchmarkRows.hpp"
#include "BenchmarkRunner.hpp"

#if !defined(CATCH_AMALGAMATED_HPP_INCLUDED)
#    include <Canonique/Catch3/Benchmark/Affinity.hpp>

#    include "../BenchmarkEngine.hpp"
#endif

#if defined(_WIN32)
#    include <fcntl.h>
#    include <io.h>
#else
#    include <cerrno>
#    include <fcntl.h>
#    include <unistd.h>
#endif

namespace Canonique::Catch3::Runner
{
    namespace
    {
        using Progmasoft::Catch3::Runner::Error;
        using Progmasoft::Catch3::Runner::JsonValue;
        using Progmasoft::Catch3::Runner::Mode;
        using Progmasoft::Catch3::Runner::Options;
        using Progmasoft::Catch3::Runner::Status;

        /// A second handle to standard output, with the first one turned to
        /// standard error; -1 when the system refuses.
        int
        TakeStandardOutput() noexcept
        {
#if defined(_WIN32)
            const int saved = _dup(1);
            if (saved >= 0 && _dup2(2, 1) != 0)
            {
                _close(saved);
                return -1;
            }
#else
            // Programs that a test starts must not hold the report's pipe.
            const int saved = fcntl(1, F_DUPFD_CLOEXEC, 3);
            if (saved >= 0 && dup2(2, 1) < 0)
            {
                close(saved);
                return -1;
            }
#endif
            return saved;
        }

        void
        ReturnStandardOutput(int saved) noexcept
        {
#if defined(_WIN32)
            static_cast<void>(_dup2(saved, 1));
            static_cast<void>(_close(saved));
#else
            static_cast<void>(dup2(saved, 1));
            static_cast<void>(close(saved));
#endif
        }

        bool
        WriteAll(int handle, std::string_view text) noexcept
        {
#if defined(_WIN32)
            // The document has its line ends already.
            static_cast<void>(_setmode(handle, _O_BINARY));
#endif
            while (!text.empty())
            {
#if defined(_WIN32)
                const auto size = static_cast<unsigned>(
                    text.size() < (1U << 20U) ? text.size() : (1U << 20U));
                const int written = _write(handle, text.data(), size);
#else
                const auto written = write(handle, text.data(), text.size());
                if (written < 0 && errno == EINTR)
                {
                    continue;
                }
#endif
                if (written <= 0)
                {
                    return false;
                }
                text.remove_prefix(static_cast<std::size_t>(written));
            }
            return true;
        }

        void
        FlushStandardOutput()
        {
            std::cout.flush();
            static_cast<void>(std::fflush(stdout));
        }

        /// Which counters the tables have columns for. "none" of catch3.json
        /// is only where the code starts, so what it counts anyway is shown.
        BenchCounterMode
        ShownCounters(const Options &options)
        {
            const BenchSettings &settings = options.bench.settings;
            if (settings.commandLine.counters)
            {
                return *settings.commandLine.counters;
            }
            return settings.project.counters == BenchCounterMode::kAll
                       ? BenchCounterMode::kAll
                       : BenchCounterMode::kAuto;
        }

        /// The entries of one attempt. A report that cannot be read counts
        /// in `broken`.
        std::vector<JsonValue>
        AttemptEntries(const Progmasoft::Catch3::Attempt &attempt,
                       std::size_t &broken)
        {
            std::vector<JsonValue> entries;
            for (const std::string &text : attempt.benchmarkReports)
            {
                auto report = Progmasoft::Catch3::Runner::ParseJson(
                    text,
                    Progmasoft::Catch3::Runner::JsonNumbers::kKeepText);
                if (!report)
                {
                    ++broken;
                    continue;
                }
                entries.push_back(std::move(*report));
            }
            return entries;
        }

        /// Those of a test: of its last attempt, or, when it ran in several
        /// processes, one entry for each benchmark over all of them.
        std::vector<JsonValue>
        TestEntries(const Progmasoft::Catch3::TestResult &test,
                    std::size_t &broken)
        {
#if !defined(CATCH_AMALGAMATED_HPP_INCLUDED)
            std::vector<std::vector<JsonValue>> processes;
            for (const auto &attempt : test.attempts)
            {
                if (attempt.benchmarkProcess)
                {
                    auto entries = AttemptEntries(attempt, broken);
                    if (!entries.empty())
                    {
                        processes.push_back(std::move(entries));
                    }
                }
            }
            if (!processes.empty())
            {
                return Detail::PoolBenchEntries(processes);
            }
#endif
            return test.attempts.empty()
                       ? std::vector<JsonValue>{}
                       : AttemptEntries(test.attempts.back(), broken);
        }

        std::vector<JsonValue>
        Entries(const Progmasoft::Catch3::RunResult &run, std::size_t &broken)
        {
            std::vector<JsonValue> entries;
            for (const auto &test : run.tests)
            {
                for (const JsonValue &report : TestEntries(test, broken))
                {
                    JsonValue entry = JsonValue::Object();
                    entry.Set("test", ValidUtf8(test.name));
                    for (const auto &[name, value] : report.Members())
                    {
                        entry.Set(name, value);
                    }
                    entries.push_back(std::move(entry));
                }
            }
            return entries;
        }

        /// The document of a run: its entries and what a later comparison with
        /// it has to know.
        JsonValue
        RunDocument(const Options &options,
                    std::string_view binary,
                    const std::string &commit,
                    std::vector<JsonValue> entries)
        {
            JsonValue run = JsonValue::Object();
            if (!commit.empty())
            {
                run.Set("commit", ValidUtf8(commit));
            }
            run.Set("processes", options.bench.processes);
#if !defined(CATCH_AMALGAMATED_HPP_INCLUDED)
            run.Set("platform", Detail::BenchPlatformJson());
#endif
            JsonValue document = BenchDocument(binary, std::move(entries));
            // "benchmarks" stays last: what describes the run reads first.
            auto &members = document.MutableMembers();
            auto &added = run.MutableMembers();
            members.insert(std::prev(members.end()),
                           std::make_move_iterator(added.begin()),
                           std::make_move_iterator(added.end()));
            return document;
        }

        /// The tests whose benchmarks may be slower without failing the run.
        std::set<std::string>
        Excused(const Options &options,
                const Progmasoft::Catch3::RunResult &run)
        {
            std::set<std::string> tests;
            if (options.quarantine
                != Progmasoft::Catch3::Runner::QuarantineMode::kReport)
            {
                for (const auto &test : run.tests)
                {
                    if (test.quarantined)
                    {
                        tests.insert(ValidUtf8(test.name));
                    }
                }
            }
            return tests;
        }

        std::vector<Progmasoft::Catch3::Runner::BenchTimeRecord>
        Records(const JsonValue &document)
        {
            std::vector<Progmasoft::Catch3::Runner::BenchTimeRecord> records;
            BenchIdentities identities;
            const JsonValue *entry = nullptr;
            for (const Row &row : Rows(document))
            {
                if (row.entry != entry)
                {
                    entry = row.entry;
                    identities.Entry(*entry);
                }
                const auto identity = identities.Result(*row.cell, *row.result);
                const JsonValue &time
                    = (*row.result)["nanosecondsPerIteration"];
                if (!time.IsNumber())
                {
                    continue;
                }
                Progmasoft::Catch3::Runner::BenchTimeRecord record;
                record.name = identity.label;
                record.nanoseconds = time.AsNumber();
                record.samples = static_cast<std::size_t>(
                    (*row.result)["samples"].AsUnsigned());
                record.processes = static_cast<std::size_t>(
                    (*row.entry)["processes"].AsUnsigned(1));
                records.push_back(std::move(record));
            }
            return records;
        }

        void
        Say(std::FILE *console, const std::string &line)
        {
            const std::string text = "Catch3: " + line + "\n";
            static_cast<void>(
                std::fwrite(text.data(), 1, text.size(), console));
            static_cast<void>(std::fflush(console));
        }

        /// What of a comparison has to be said beside the report: everything
        /// when no table shows it, and always what fails the run.
        void
        SayComparison(const BenchComparisonSummary &summary,
                      const std::string &source,
                      bool tabled,
                      std::FILE *console)
        {
            const std::string against = "the baseline '" + source + "'";
            if (!tabled)
            {
                Say(console,
                    std::to_string(summary.compared) + " result(s) compared "
                        + "with " + against);
                for (const std::string &warning : summary.warnings)
                {
                    Say(console, "warning: " + warning);
                }
                if (!summary.onlyCurrent.empty())
                {
                    Say(console,
                        "not in the baseline: " + Listed(summary.onlyCurrent));
                }
                if (!summary.onlyBaseline.empty())
                {
                    Say(console,
                        "only in the baseline: "
                            + Listed(summary.onlyBaseline));
                }
            }
            if (!summary.quarantined.empty())
            {
                Say(console,
                    "slower than " + against
                        + ", in quarantine: " + Listed(summary.quarantined));
            }
            if (!summary.regressions.empty())
            {
                Say(console,
                    "slower than " + against + ": "
                        + Listed(summary.regressions));
            }
        }
    } // namespace

    Progmasoft::Catch3::Runner::Expected<BenchGate>
    PrepareBenchGate(const Options &options,
                     const std::filesystem::path &directory,
                     std::string_view binary)
    {
        BenchGate gate;
        gate.request = options.bench.baseline;
        switch (gate.request.action)
        {
            case BenchBaselineAction::kNone:
                return gate;
            case BenchBaselineAction::kSave:
                gate.file
                    = BenchBaselineFile(directory, binary, gate.request.value);
                return gate;
            case BenchBaselineAction::kCompare:
            {
                gate.file
                    = BenchBaselineFile(directory, binary, gate.request.value);
                std::error_code error;
                if (!std::filesystem::exists(gate.file, error))
                {
                    return Error{
                        "there is no baseline '" + gate.request.value + "' at '"
                        + Canonique::Catch3::Detail::PathText(gate.file)
                        + "'; make one with --bench-baseline=save:"
                        + gate.request.value
                    };
                }
                break;
            }
            case BenchBaselineAction::kFile:
                gate.file = gate.request.value;
                break;
        }
        auto baseline = LoadBenchBaseline(gate.file);
        if (!baseline)
        {
            return baseline.GetError();
        }
        gate.baseline = std::move(*baseline);
        return gate;
    }

    Status
    FinishBenchOptions(Options &options)
    {
        if (options.mode != Mode::kRun && options.mode != Mode::kListTests
            && options.mode != Mode::kListTags)
        {
            return Status::Ok();
        }
        const BenchSettings &settings = options.bench.settings;
        // Only a pair of one source can be wrong: across sources, the higher
        // one wins when a run starts.
        const BenchValues &typed = settings.commandLine;
        const bool bothTyped = typed.minimumTime && typed.maximumTime;
        const bool neitherTyped = !typed.minimumTime && !typed.maximumTime;
        const BenchValues &pair = bothTyped ? typed : settings.project;
        if ((bothTyped || neitherTyped) && pair.minimumTime && pair.maximumTime
            && *pair.minimumTime > *pair.maximumTime)
        {
            return Error{ "--bench-min-time is above --bench-max-time" };
        }
#if !defined(CATCH_AMALGAMATED_HPP_INCLUDED)
        if (options.mode == Mode::kRun && settings.pinCpu)
        {
            const CpuPin pin(*settings.pinCpu);
            // Where pinning is not possible at all, the audit says that the
            // benchmarks ran unpinned.
            if (pin.Status() != PinStatus::kOk
                && pin.Status() != PinStatus::kUnsupported)
            {
                return Error{ "--bench-pin-cpu="
                              + std::to_string(*settings.pinCpu)
                              + " takes the number of a CPU that this process "
                                "may run on" };
            }
        }
#endif
#if defined(CATCH_AMALGAMATED_HPP_INCLUDED)
        // There is no engine to pool or to compare with.
        if ((options.bench.processesTyped && options.bench.processes > 1U)
            || options.bench.baseline.action != BenchBaselineAction::kNone)
        {
            return Error{ "--bench-processes and --bench-baseline need the "
                          "benchmark engine, which the single-file "
                          "distribution does not have" };
        }
        options.bench.processes = 1;
#endif
        if (options.mode == Mode::kRun && options.bench.processes > 1U)
        {
            // Both run a test where no process can be started for it, or
            // make of its processes something else.
            const char *other = nullptr;
            if (options.inProcess)
            {
                other = "--in-process, which --break also sets";
            }
            else if (options.repeat > 1U)
            {
                other = "--repeat";
            }
            if (other != nullptr)
            {
                if (options.bench.processesTyped)
                {
                    return Error{ "--bench-processes cannot be used with "
                                  + std::string{ other } };
                }
                options.bench.processes = 1;
            }
        }
        if (options.bench.only)
        {
            if (options.testSpecs.empty())
            {
                // Names the hidden tests too.
                options.testSpecs.emplace_back("[!benchmark]");
            }
            // Benchmarks that share the machine disturb each other.
            if (options.jobs == 0)
            {
                options.jobs = 1;
            }
        }
        return Status::Ok();
    }

#if defined(CATCH_AMALGAMATED_HPP_INCLUDED)
    BenchConnection::BenchConnection(
        const Options & /*options*/,
        // NOLINTNEXTLINE(performance-unnecessary-value-param)
        std::function<void(const JsonValue &)> /*send*/)
    {}

    BenchConnection::~BenchConnection() = default;
#else
    BenchConnection::BenchConnection(
        const Options &options,
        std::function<void(const JsonValue &)> send)
    {
        BenchSettings settings = options.bench.settings;
        settings.skip = options.skipBenchmarks;
        Detail::UseBenchSettings(settings);
        Detail::SetBenchObserver([send = std::move(send)](
                                     const BenchReport &report) {
            JsonValue message
                = Progmasoft::Catch3::Runner::Message("bench-report");
            // As text, so that the runner keeps every digit.
            message.Set("report", Detail::BenchEntryJson(report).ToString());
            send(message);
        });
    }

    BenchConnection::~BenchConnection()
    {
        Detail::SetBenchObserver({});
        Detail::UseBenchSettings({});
    }
#endif

    BenchOutput::BenchOutput(const Options &options)
        : options_(options)
    {
        if (options.mode == Mode::kRun
            && options.bench.format != BenchReportFormat::kConsole)
        {
            FlushStandardOutput();
            saved_ = TakeStandardOutput();
            ok_ = saved_ >= 0;
        }
    }

    BenchOutput::~BenchOutput()
    {
        if (saved_ >= 0)
        {
            FlushStandardOutput();
            ReturnStandardOutput(saved_);
        }
    }

    void
    BenchOutput::Use(BenchGate gate, std::string commit)
    {
        gate_ = std::move(gate);
        commit_ = std::move(commit);
    }

    void
    BenchOutput::Mark(Progmasoft::Catch3::RunResult &run) const
    {
        for (auto &test : run.tests)
        {
            if (const auto found = slower_.find(ValidUtf8(test.name));
                found != slower_.end())
            {
                test.benchmarkRegressions = found->second;
            }
        }
    }

    void
    BenchOutput::Save(const Progmasoft::Catch3::RunResult &run,
                      const JsonValue &document,
                      std::size_t broken,
                      std::FILE *console)
    {
        // A run that failed may have left benchmarks out, and a baseline
        // without them would pass them by from then on.
        const bool failed
            = broken > 0
              || std::any_of(run.tests.begin(),
                             run.tests.end(),
                             [](const auto &test) {
                                 return Progmasoft::Catch3::IsFailure(
                                     test.outcome);
                             });
        if (failed)
        {
            Say(console,
                "the baseline '" + gate_.request.value
                    + "' was not saved, because the run failed");
            return;
        }
        // Every shard would write the file with its own part of the tests,
        // and the last one would win.
        if (run.shardCount > 1)
        {
            ok_ = false;
            Say(console,
                "the baseline '" + gate_.request.value
                    + "' was not saved: a shard runs only a part of the tests");
            return;
        }
        if (Rows(document).empty())
        {
            Say(console,
                "the baseline '" + gate_.request.value
                    + "' was not saved: no benchmark has a result");
            return;
        }
        if (auto status = SaveBenchBaseline(gate_.file, document); !status)
        {
            ok_ = false;
            Say(console,
                "the baseline '" + gate_.request.value
                    + "' was not saved: " + status.GetError().Message());
            return;
        }
        if (options_.verbosity != Progmasoft::Catch3::Runner::Verbosity::kQuiet)
        {
            Say(console,
                "saved the baseline '" + gate_.request.value + "' to "
                    + Canonique::Catch3::Detail::PathText(gate_.file));
        }
    }

    void
    BenchOutput::Report(const Progmasoft::Catch3::RunResult &run,
                        std::FILE *console)
    {
        const BenchReportFormat format = options_.bench.format;
        const BenchCounterMode counters = ShownCounters(options_);
        std::size_t broken = 0;
        std::vector<JsonValue> entries = Entries(run, broken);
        if (broken > 0)
        {
            // A report that leaves out a benchmark without a word would pass
            // for a whole one.
            ok_ = false;
            const std::string text
                = "Catch3: " + std::to_string(broken)
                  + " benchmark report(s) could not be read\n";
            static_cast<void>(
                std::fwrite(text.data(), 1, text.size(), console));
        }
        JsonValue document
            = RunDocument(options_, run.binary, commit_, std::move(entries));
        const bool results = !Rows(document).empty();
        std::optional<BenchComparisonSummary> compared;
        std::string source;
        if (gate_.baseline)
        {
            source = Visible(gate_.request.value);
            compared = CompareBenchDocument(document,
                                            *gate_.baseline,
                                            source,
                                            Excused(options_, run));
            regressed_ = !compared->regressions.empty();
            slower_ = compared->regressedTests;
        }
        history_ = Records(document);

        bool tabled = false;
        if (format == BenchReportFormat::kConsole)
        {
            // A quiet run says nothing about the benchmarks that happen to
            // be among its tests.
            const bool wanted
                = options_.verbosity
                      != Progmasoft::Catch3::Runner::Verbosity::kQuiet
                  || options_.bench.only;
            if (wanted && results)
            {
                const std::string text = BenchTable(document, counters);
                static_cast<void>(
                    std::fwrite(text.data(), 1, text.size(), console));
                static_cast<void>(std::fflush(console));
                tabled = true;
            }
        }
        else if (saved_ >= 0)
        {
            std::string text;
            if (format == BenchReportFormat::kJson)
            {
                text = document.ToPrettyString();
            }
            else if (format == BenchReportFormat::kMarkdown)
            {
                text = BenchMarkdown(document, counters);
                tabled = results;
            }
            else
            {
                text = BenchCsv(document);
            }
            ok_ = WriteAll(saved_, text) && ok_;
        }
        if (compared)
        {
            SayComparison(*compared, source, tabled, console);
        }
        if (gate_.request.action == BenchBaselineAction::kSave)
        {
            Save(run, document, broken, console);
        }
    }
} // namespace Canonique::Catch3::Runner
