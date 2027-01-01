// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

#include "BenchmarkFlags.hpp"

namespace Canonique::Catch3::Runner
{
    namespace
    {
        using Progmasoft::Catch3::Runner::Error;
        using Progmasoft::Catch3::Runner::Options;
        using Progmasoft::Catch3::Runner::ParseDecimal;
        using Progmasoft::Catch3::Runner::ParseUnsigned;
        using Progmasoft::Catch3::Runner::ReadChoice;
        using Progmasoft::Catch3::Runner::Status;

        /// An hour: longer than any measurement, and far from where
        /// nanoseconds overflow.
        constexpr double kMaximumSeconds = 3600.0;
        constexpr std::uint64_t kMaximumCpu = 65535;
        constexpr std::uint64_t kMaximumProcesses = 64;

        /// The values of the source being read, for the caller to change.
        BenchValues &
        // cppcheck-suppress constParameterReference
        Values(Options &options)
        {
            return options.bench.readingProject
                       ? options.bench.settings.project
                       : options.bench.settings.commandLine;
        }

        /// Keep the argument for the workers, in place of an earlier one of
        /// the same option, as when the command line overrides catch3.json.
        void
        Forward(Options &options, std::string_view name, std::string_view value)
        {
            const std::string option = "--" + std::string{ name };
            const auto same = [&](const std::string &argument) {
                return argument == option
                       || argument.rfind(option + "=", 0) == 0;
            };
            for (auto *list :
                 { &options.bench.forwarded, &options.bench.forwardedProject })
            {
                list->erase(std::remove_if(list->begin(), list->end(), same),
                            list->end());
            }
            auto &target = options.bench.readingProject
                               ? options.bench.forwardedProject
                               : options.bench.forwarded;
            target.push_back(
                value.empty() ? option : option + "=" + std::string{ value });
        }

        Status
        Wrong(std::string_view name,
              std::string_view takes,
              const std::string &value)
        {
            return Error{ "--" + std::string{ name } + " takes "
                          + std::string{ takes } + ", not '" + value + "'" };
        }

        Status
        ReadShare(Options &options,
                  std::string_view name,
                  const std::string &value,
                  std::optional<double> &target)
        {
            const auto percent = ParseDecimal(value);
            if (!percent || !(*percent > 0.0) || *percent > 100.0)
            {
                return Wrong(name,
                             "a percentage above 0 and at most 100",
                             value);
            }
            target = *percent / 100.0;
            Forward(options, name, value);
            return Status::Ok();
        }

        Status
        ReadSeconds(Options &options,
                    std::string_view name,
                    const std::string &value,
                    bool zeroAllowed,
                    std::optional<std::chrono::nanoseconds> &target)
        {
            constexpr double kNanosecond = 1e-9;
            const auto seconds = ParseDecimal(value);
            const bool zero = seconds && !(*seconds > 0.0);
            if (!seconds || *seconds > kMaximumSeconds
                || (*seconds < kNanosecond && !(zeroAllowed && zero)))
            {
                return Wrong(name,
                             zeroAllowed ? "seconds from 0 to 3600"
                                         : "seconds from 0.000000001 to 3600",
                             value);
            }
            target = std::chrono::nanoseconds(std::llround(*seconds * 1e9));
            Forward(options, name, value);
            return Status::Ok();
        }

        Status
        Switch(Options &options, std::string_view name, bool &target)
        {
            target = true;
            Forward(options, name, {});
            return Status::Ok();
        }
    } // namespace

    const std::vector<BenchFlag> &
    BenchFlags()
    {
        static const auto *flags = new std::vector<BenchFlag>{
            { "bench",
              "",
              "run only the benchmarks, one at a time unless --jobs says "
              "otherwise",
              [](Options &options, const std::string &) {
                  options.bench.only = true;
                  options.skipBenchmarks = false;
                  return Status::Ok();
              } },
            { "bench-precision",
              "PCT",
              "measure until the median is known to this percentage",
              [](Options &options, const std::string &value) {
                  return ReadShare(options,
                                   "bench-precision",
                                   value,
                                   Values(options).precision);
              } },
            { "bench-min-time",
              "SEC",
              "measure each case for at least this long",
              [](Options &options, const std::string &value) {
                  return ReadSeconds(options,
                                     "bench-min-time",
                                     value,
                                     false,
                                     Values(options).minimumTime);
              } },
            { "bench-max-time",
              "SEC",
              "measure each case for about this long at most",
              [](Options &options, const std::string &value) {
                  return ReadSeconds(options,
                                     "bench-max-time",
                                     value,
                                     false,
                                     Values(options).maximumTime);
              } },
            { "bench-warmup",
              "SEC",
              "run each case this long before measuring",
              [](Options &options, const std::string &value) {
                  return ReadSeconds(options,
                                     "bench-warmup",
                                     value,
                                     true,
                                     Values(options).warmup);
              } },
            { "bench-interleave",
              "on|off",
              "let the candidates of a group take turns (default on)",
              [](Options &options, const std::string &value) {
                  auto status
                      = ReadChoice<bool>(value,
                                         "bench-interleave",
                                         { { "on", true }, { "off", false } },
                                         options.bench.settings.interleave);
                  if (status)
                  {
                      Forward(options, "bench-interleave", value);
                  }
                  return status;
              } },
            { "bench-pin-cpu",
              "N",
              "pin a thread that measures alone to CPU N",
              [](Options &options, const std::string &value) {
                  const auto cpu = ParseUnsigned(value);
                  if (!cpu || *cpu > kMaximumCpu)
                  {
                      return Wrong("bench-pin-cpu",
                                   "a CPU number from 0 to 65535",
                                   value);
                  }
                  options.bench.settings.pinCpu = static_cast<int>(*cpu);
                  Forward(options, "bench-pin-cpu", value);
                  return Status::Ok();
              } },
            { "bench-counters",
              "auto|all|none",
              "the processor and system counters to read and show",
              [](Options &options, const std::string &value) {
                  BenchCounterMode mode = BenchCounterMode::kAuto;
                  auto status = ReadChoice<BenchCounterMode>(
                      value,
                      "bench-counters",
                      { { "auto", BenchCounterMode::kAuto },
                        { "all", BenchCounterMode::kAll },
                        { "none", BenchCounterMode::kNone } },
                      mode);
                  if (status)
                  {
                      Values(options).counters = mode;
                      Forward(options, "bench-counters", value);
                  }
                  return status;
              } },
            { "bench-alloc",
              "",
              "count the allocations of the measured loops",
              [](Options &options, const std::string &) {
                  Values(options).trackAllocations = true;
                  Forward(options, "bench-alloc", {});
                  return Status::Ok();
              } },
            { "bench-strict",
              "",
              "fail a benchmark when the environment disturbs measurements",
              [](Options &options, const std::string &) {
                  return Switch(options,
                                "bench-strict",
                                options.bench.settings.strict);
              } },
            { "bench-no-assert",
              "",
              "do not fail a test for a benchmark's budget",
              [](Options &options, const std::string &) {
                  return Switch(options,
                                "bench-no-assert",
                                options.bench.settings.noAssert);
              } },
            { "bench-threshold",
              "PCT",
              "the smallest difference from a baseline that counts",
              [](Options &options, const std::string &value) {
                  return ReadShare(options,
                                   "bench-threshold",
                                   value,
                                   Values(options).threshold);
              } },
            { "bench-confidence",
              "X",
              "the confidence of the intervals, between 0 and 1",
              [](Options &options, const std::string &value) {
                  const auto confidence = ParseDecimal(value);
                  if (!confidence || !(*confidence > 0.0)
                      || !(*confidence < 1.0))
                  {
                      return Wrong("bench-confidence",
                                   "a number above 0 and below 1",
                                   value);
                  }
                  Values(options).confidence = confidence;
                  Forward(options, "bench-confidence", value);
                  return Status::Ok();
              } },
            { "bench-format",
              "console|json|markdown|csv",
              "how results are written; all but console have standard output "
              "to themselves",
              [](Options &options, const std::string &value) {
                  return ReadChoice<BenchReportFormat>(
                      value,
                      "bench-format",
                      { { "console", BenchReportFormat::kConsole },
                        { "json", BenchReportFormat::kJson },
                        { "markdown", BenchReportFormat::kMarkdown },
                        { "csv", BenchReportFormat::kCsv } },
                      options.bench.format);
              } },
            { "bench-processes",
              "N",
              "run each benchmark in N fresh processes and pool their samples",
              [](Options &options, const std::string &value) {
                  const auto processes = ParseUnsigned(value);
                  if (!processes || *processes == 0U
                      || *processes > kMaximumProcesses)
                  {
                      return Wrong("bench-processes",
                                   "a number of processes from 1 to 64",
                                   value);
                  }
                  BenchRunOptions &bench = options.bench;
                  if (!bench.readingProject || !bench.processesTyped)
                  {
                      bench.processes = static_cast<std::size_t>(*processes);
                      bench.processesTyped = !bench.readingProject;
                  }
                  return Status::Ok();
              } },
            { "bench-baseline",
              "save:NAME|compare:NAME|FILE",
              "keep the results, or compare with kept ones and fail when "
              "slower",
              [](Options &options, const std::string &value) {
                  auto request = ParseBenchBaseline(value);
                  if (!request)
                  {
                      return Status{ request.GetError() };
                  }
                  options.bench.baseline = std::move(*request);
                  return Status::Ok();
              } },
        };
        return *flags;
    }
} // namespace Canonique::Catch3::Runner
