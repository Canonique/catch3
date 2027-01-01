// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3/Benchmark/Environment.hpp>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "BenchmarkSystem.hpp"

namespace Canonique::Catch3
{
    namespace
    {
        namespace fs = std::filesystem;

        /// The first word of a system file, or nothing when it cannot be
        /// read.
        [[nodiscard]] std::optional<std::string>
        ReadWord(const fs::path &file)
        {
            std::ifstream stream(file);
            std::string word;
            if (!(stream >> word))
            {
                return std::nullopt;
            }
            return word;
        }

        [[nodiscard]] EnvironmentFinding
        Finding(EnvironmentCheck check,
                EnvironmentVerdict verdict,
                std::string detail)
        {
            return { check, verdict, std::move(detail) };
        }

        /// A finding from one property of the build, where `wanted` is the
        /// value that does not disturb measurements.
        [[nodiscard]] EnvironmentFinding
        FromBuild(EnvironmentCheck check,
                  const std::optional<bool> &value,
                  bool wanted,
                  std::string_view fine,
                  std::string_view disturbing,
                  std::string_view unknown)
        {
            if (!value)
            {
                return Finding(check,
                               EnvironmentVerdict::kUnknown,
                               std::string(unknown));
            }
            if (*value == wanted)
            {
                return Finding(check,
                               EnvironmentVerdict::kOk,
                               std::string(fine));
            }
            return Finding(check,
                           EnvironmentVerdict::kWarning,
                           std::string(disturbing));
        }

        [[nodiscard]] EnvironmentFinding
        SanitizerFinding(const BuildFacts &build)
        {
            const auto check = EnvironmentCheck::kSanitizer;
            std::string found;
            bool allKnown = true;
            const std::initializer_list<
                std::pair<const std::optional<bool> *, std::string_view>>
                sanitizers{
                    { &build.addressSanitizer, "address" },
                    { &build.threadSanitizer, "thread" },
                    { &build.memorySanitizer, "memory" },
                };
            for (const auto &[value, name] : sanitizers)
            {
                if (!value->has_value())
                {
                    allKnown = false;
                }
                else if (**value)
                {
                    found += found.empty() ? "" : " and ";
                    found += name;
                }
            }
            if (!found.empty())
            {
                return Finding(check,
                               EnvironmentVerdict::kWarning,
                               "built with the " + found + " sanitizer");
            }
            if (!allKnown)
            {
                return Finding(check,
                               EnvironmentVerdict::kUnknown,
                               "the compiler does not say whether a sanitizer "
                               "is on");
            }
            return Finding(check,
                           EnvironmentVerdict::kOk,
                           "no address, thread or memory sanitizer");
        }

        /// The numbers of the cpuN directories, in rising order.
        [[nodiscard]] std::vector<int>
        ListedCpus(const fs::path &directory)
        {
            std::vector<int> cpus;
            std::error_code error;
            for (fs::directory_iterator entry(directory, error), end;
                 !error && entry != end;
                 entry.increment(error))
            {
                const std::string name = entry->path().filename().string();
                if (name.size() <= 3 || name.size() > 12
                    || name.compare(0, 3, "cpu") != 0
                    || name.find_first_not_of("0123456789", 3)
                           != std::string::npos)
                {
                    continue;
                }
                cpus.push_back(std::stoi(name.substr(3)));
            }
            std::sort(cpus.begin(), cpus.end());
            return cpus;
        }

        [[nodiscard]] fs::path
        CpuFile(const fs::path &directory, int cpu, std::string_view name)
        {
            return directory / ("cpu" + std::to_string(cpu)) / "cpufreq"
                   / std::string(name);
        }

        [[nodiscard]] EnvironmentFinding
        GovernorFinding(const fs::path &directory, const std::vector<int> &cpus)
        {
            const auto check = EnvironmentCheck::kFrequencyGovernor;
            std::size_t unread = 0;
            std::size_t slower = 0;
            std::string first;
            for (const int cpu : cpus)
            {
                const auto governor
                    = ReadWord(CpuFile(directory, cpu, "scaling_governor"));
                if (!governor)
                {
                    ++unread;
                }
                else if (*governor != "performance")
                {
                    ++slower;
                    if (first.empty())
                    {
                        first = "CPU " + std::to_string(cpu) + " uses the "
                                + *governor + " governor";
                    }
                }
            }
            if (slower > 0)
            {
                if (slower > 1)
                {
                    first += " (" + std::to_string(slower)
                             + " CPUs are not on performance)";
                }
                return Finding(check, EnvironmentVerdict::kWarning, first);
            }
            if (cpus.empty() || unread > 0)
            {
                return Finding(check,
                               EnvironmentVerdict::kUnknown,
                               "the frequency governor cannot be read");
            }
            return Finding(check,
                           EnvironmentVerdict::kOk,
                           "the performance governor is on");
        }

        [[nodiscard]] EnvironmentFinding
        MultithreadingFinding(const fs::path &directory)
        {
            const auto check = EnvironmentCheck::kSimultaneousMultithreading;
            const auto active = directory.empty()
                                    ? std::nullopt
                                    : ReadWord(directory / "smt" / "active");
            if (active == "0")
            {
                return Finding(check,
                               EnvironmentVerdict::kOk,
                               "simultaneous multithreading is off");
            }
            if (active == "1")
            {
                return Finding(check,
                               EnvironmentVerdict::kWarning,
                               "simultaneous multithreading is on, so a "
                               "sibling thread can take from the core");
            }
            return Finding(check,
                           EnvironmentVerdict::kUnknown,
                           "simultaneous multithreading cannot be read");
        }

        /// Whether the processor may raise its frequency; nothing when no file
        /// says.
        [[nodiscard]] std::optional<bool>
        ReadTurbo(const fs::path &directory, const std::vector<int> &cpus)
        {
            if (directory.empty())
            {
                return std::nullopt;
            }
            // intel_pstate says it the other way round.
            const auto noTurbo
                = ReadWord(directory / "intel_pstate" / "no_turbo");
            if (noTurbo == "0" || noTurbo == "1")
            {
                return noTurbo == "0";
            }
            const auto boost = ReadWord(directory / "cpufreq" / "boost");
            if (boost == "1")
            {
                return true;
            }
            // Some drivers have the switch for each CPU.
            bool allRead = !cpus.empty();
            for (const int cpu : cpus)
            {
                const auto own = ReadWord(CpuFile(directory, cpu, "boost"));
                if (own == "1")
                {
                    return true;
                }
                allRead = allRead && own == "0";
            }
            if (boost == "0" || allRead)
            {
                return false;
            }
            return std::nullopt;
        }

        [[nodiscard]] EnvironmentFinding
        PinningFinding(const Detail::AffinityResult &result,
                       const std::vector<int> &cpus)
        {
            const auto check = EnvironmentCheck::kPinning;
            if (result.status != PinStatus::kOk || cpus.empty())
            {
                return Finding(check,
                               EnvironmentVerdict::kUnknown,
                               result.status == PinStatus::kUnsupported
                                   ? "this system cannot pin a thread"
                                   : "the CPUs of the thread cannot be read");
            }
            if (cpus.size() == 1)
            {
                return Finding(check,
                               EnvironmentVerdict::kOk,
                               "the thread is pinned to CPU "
                                   + std::to_string(cpus.front()));
            }
            return Finding(check,
                           EnvironmentVerdict::kWarning,
                           "the thread is not pinned and may run on "
                               + std::to_string(cpus.size()) + " CPUs");
        }
    } // namespace

    std::string_view
    EnvironmentCheckName(EnvironmentCheck check) noexcept
    {
        switch (check)
        {
            case EnvironmentCheck::kOptimization:
                return "optimization";
            case EnvironmentCheck::kAssertions:
                return "assertions";
            case EnvironmentCheck::kSanitizer:
                return "sanitizer";
            case EnvironmentCheck::kUndefinedBehaviorSanitizer:
                return "undefined behavior sanitizer";
            case EnvironmentCheck::kCoverage:
                return "coverage";
            case EnvironmentCheck::kFrequencyGovernor:
                return "frequency governor";
            case EnvironmentCheck::kSimultaneousMultithreading:
                return "simultaneous multithreading";
            case EnvironmentCheck::kTurbo:
                return "turbo";
            case EnvironmentCheck::kPinning:
                return "pinning";
        }
        return "unknown check";
    }

    std::string_view
    EnvironmentVerdictName(EnvironmentVerdict verdict) noexcept
    {
        switch (verdict)
        {
            case EnvironmentVerdict::kOk:
                return "ok";
            case EnvironmentVerdict::kWarning:
                return "warning";
            case EnvironmentVerdict::kUnknown:
                return "unknown";
        }
        return "unknown";
    }

    namespace Detail
    {
        std::vector<EnvironmentFinding>
        AuditEnvironment(const BuildFacts &build,
                         const fs::path &cpuDirectory,
                         AffinitySystem &affinity)
        {
            std::vector<int> allowed;
            const AffinityResult result = affinity.ReadCpus(allowed);

            // The CPUs the thread may run on, or all of them when that cannot
            // be told.
            std::vector<int> cpus;
            if (!cpuDirectory.empty())
            {
                cpus = result.status == PinStatus::kOk && !allowed.empty()
                           ? allowed
                           : ListedCpus(cpuDirectory);
            }

            std::vector<EnvironmentFinding> findings;
            findings.push_back(
                FromBuild(EnvironmentCheck::kOptimization,
                          build.optimized,
                          true,
                          "built with optimization",
                          "built without optimization",
                          "the compiler does not say whether it optimized"));
            findings.push_back(
                FromBuild(EnvironmentCheck::kAssertions,
                          build.assertions,
                          false,
                          "assert() is off",
                          "assert() is on, since NDEBUG is not defined",
                          "it is not known whether assert() is on"));
            findings.push_back(SanitizerFinding(build));
            findings.push_back(FromBuild(
                EnvironmentCheck::kUndefinedBehaviorSanitizer,
                build.undefinedBehaviorSanitizer,
                false,
                "no sanitizer for undefined behavior",
                "built with the undefined behavior sanitizer",
                "the compiler does not say whether the undefined behavior "
                "sanitizer is on"));
            findings.push_back(
                FromBuild(EnvironmentCheck::kCoverage,
                          build.coverage,
                          false,
                          "no coverage or profile instrumentation",
                          "built with coverage or profile instrumentation",
                          "it cannot be told whether coverage is on"));
            findings.push_back(GovernorFinding(cpuDirectory, cpus));
            findings.push_back(MultithreadingFinding(cpuDirectory));
            findings.push_back(
                FromBuild(EnvironmentCheck::kTurbo,
                          ReadTurbo(cpuDirectory, cpus),
                          false,
                          "turbo is off",
                          "turbo is on, so the frequency changes with heat "
                          "and load",
                          "turbo cannot be read"));
            findings.push_back(PinningFinding(result, allowed));
            return findings;
        }
    } // namespace Detail

    std::vector<EnvironmentFinding>
    AuditEnvironment(const BuildFacts &build)
    {
#if defined(__linux__)
        const std::filesystem::path cpuDirectory = "/sys/devices/system/cpu";
#else
        const std::filesystem::path cpuDirectory;
#endif
        return Detail::AuditEnvironment(build,
                                        cpuDirectory,
                                        Detail::SystemAffinity());
    }
} // namespace Canonique::Catch3
