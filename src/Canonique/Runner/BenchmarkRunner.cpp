// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The single-file distribution has the runner but not the benchmark engine, so
// what calls into the engine is left out there.

#include <Progmasoft/Catch3/Results.hpp>
#include <cstddef>
#include <iostream>
#include <utility>

#include "../../Progmasoft/Runner/Options.hpp"
#include "../../Progmasoft/Runner/Protocol.hpp"
#include "BenchmarkReport.hpp"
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

        /// The reports of the run. One that cannot be read counts in
        /// `broken`.
        std::vector<JsonValue>
        Entries(const Progmasoft::Catch3::RunResult &run, std::size_t &broken)
        {
            std::vector<JsonValue> entries;
            for (const auto &test : run.tests)
            {
                if (test.attempts.empty())
                {
                    continue;
                }
                for (const std::string &text :
                     test.attempts.back().benchmarkReports)
                {
                    auto report = Progmasoft::Catch3::Runner::ParseJson(
                        text,
                        Progmasoft::Catch3::Runner::JsonNumbers::kKeepText);
                    if (!report)
                    {
                        ++broken;
                        continue;
                    }
                    JsonValue entry = JsonValue::Object();
                    entry.Set("test", ValidUtf8(test.name));
                    for (const auto &[name, value] : report->Members())
                    {
                        entry.Set(name, value);
                    }
                    entries.push_back(std::move(entry));
                }
            }
            return entries;
        }
    } // namespace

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
        if (format == BenchReportFormat::kConsole)
        {
            // A quiet run says nothing about the benchmarks that happen to
            // be among its tests.
            const bool wanted
                = options_.verbosity
                      != Progmasoft::Catch3::Runner::Verbosity::kQuiet
                  || options_.bench.only;
            if (wanted && !entries.empty())
            {
                const std::string text
                    = BenchTable(BenchDocument(run.binary, std::move(entries)),
                                 counters);
                static_cast<void>(
                    std::fwrite(text.data(), 1, text.size(), console));
                static_cast<void>(std::fflush(console));
            }
            return;
        }
        if (saved_ < 0)
        {
            return;
        }
        const JsonValue document
            = BenchDocument(run.binary, std::move(entries));
        std::string text;
        if (format == BenchReportFormat::kJson)
        {
            text = document.ToPrettyString();
        }
        else if (format == BenchReportFormat::kMarkdown)
        {
            text = BenchMarkdown(document, counters);
        }
        else
        {
            text = BenchCsv(document);
        }
        ok_ = WriteAll(saved_, text) && ok_;
    }
} // namespace Canonique::Catch3::Runner
