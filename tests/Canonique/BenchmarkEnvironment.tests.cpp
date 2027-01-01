// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/BenchmarkSystem.hpp>
#include <Canonique/Catch3/Benchmark/Environment.hpp>
#include <Canonique/Catch3/IsolatedFilesystem.hpp>
#include <Progmasoft/Catch3.hpp>
#include <cstddef>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

using Canonique::Catch3::AuditEnvironment;
using Canonique::Catch3::BuildFacts;
using Canonique::Catch3::CurrentBuildFacts;
using Canonique::Catch3::Detail::AffinityResult;
using Canonique::Catch3::Detail::AffinitySystem;
using Canonique::Catch3::EnvironmentCheck;
using Canonique::Catch3::EnvironmentCheckName;
using Canonique::Catch3::EnvironmentFinding;
using Canonique::Catch3::EnvironmentVerdict;
using Canonique::Catch3::EnvironmentVerdictName;
using Canonique::Catch3::IsolatedFilesystem;
using Canonique::Catch3::PinStatus;

namespace
{
    constexpr std::size_t kCheckCount = 9;

    class FixedAffinity final: public AffinitySystem
    {
    public:
        explicit FixedAffinity(std::vector<int> cpus,
                               PinStatus status = PinStatus::kOk)
            : cpus_(std::move(cpus))
            , status_(status)
        {}

        AffinityResult
        ReadCpus(std::vector<int> &cpus) override
        {
            if (status_ == PinStatus::kOk)
            {
                cpus = cpus_;
            }
            return { status_, 0 };
        }

        AffinityResult
        WriteCpus(const std::vector<int> & /*cpus*/) override
        {
            return { status_, 0 };
        }

    private:
        std::vector<int> cpus_;
        PinStatus status_;
    };

    /// The facts of a build made for measuring.
    [[nodiscard]] BuildFacts
    ReleaseBuild()
    {
        BuildFacts facts;
        facts.optimized = true;
        facts.assertions = false;
        facts.addressSanitizer = false;
        facts.threadSanitizer = false;
        facts.memorySanitizer = false;
        facts.undefinedBehaviorSanitizer = false;
        facts.coverage = false;
        return facts;
    }

    [[nodiscard]] EnvironmentFinding
    Find(const std::vector<EnvironmentFinding> &findings,
         EnvironmentCheck check)
    {
        for (const auto &finding : findings)
        {
            if (finding.check == check)
            {
                return finding;
            }
        }
        return { check, EnvironmentVerdict::kUnknown, "not reported" };
    }

    /// An audit of a release build on CPU 0 with the given system files.
    [[nodiscard]] EnvironmentFinding
    AuditOne(const IsolatedFilesystem &files,
             EnvironmentCheck check,
             std::vector<int> cpus = { 0 })
    {
        FixedAffinity affinity(std::move(cpus));
        return Find(Canonique::Catch3::Detail::AuditEnvironment(ReleaseBuild(),
                                                                files.Root(),
                                                                affinity),
                    check);
    }
} // namespace

TEST_CASE("A quiet machine and a release build pass every check",
          "[canonique][benchmark][environment]")
{
    const IsolatedFilesystem files;
    files.WriteFile("cpu0/cpufreq/scaling_governor", "performance\n");
    files.WriteFile("smt/active", "0\n");
    files.WriteFile("intel_pstate/no_turbo", "1\n");
    FixedAffinity affinity({ 0 });

    const auto findings
        = Canonique::Catch3::Detail::AuditEnvironment(ReleaseBuild(),
                                                      files.Root(),
                                                      affinity);

    REQUIRE(findings.size() == kCheckCount);
    for (std::size_t index = 0; index < findings.size(); ++index)
    {
        const auto &finding = findings[index];
        INFO(EnvironmentCheckName(finding.check) << ": " << finding.detail);
        CHECK(static_cast<std::size_t>(finding.check) == index);
        CHECK(finding.verdict == EnvironmentVerdict::kOk);
        CHECK_FALSE(finding.detail.empty());
    }
}

TEST_CASE("A noisy machine and a debug build are warned about",
          "[canonique][benchmark][environment]")
{
    const IsolatedFilesystem files;
    files.WriteFile("cpu0/cpufreq/scaling_governor", "performance\n");
    files.WriteFile("cpu1/cpufreq/scaling_governor", "powersave\n");
    files.WriteFile("cpu2/cpufreq/scaling_governor", "schedutil\n");
    files.WriteFile("smt/active", "1\n");
    files.WriteFile("cpufreq/boost", "1\n");
    BuildFacts build = ReleaseBuild();
    build.optimized = false;
    build.assertions = true;
    build.addressSanitizer = true;
    build.memorySanitizer = true;
    build.undefinedBehaviorSanitizer = true;
    build.coverage = true;
    FixedAffinity affinity({ 0, 1, 2 });

    const auto findings
        = Canonique::Catch3::Detail::AuditEnvironment(build,
                                                      files.Root(),
                                                      affinity);

    for (const auto &finding : findings)
    {
        INFO(EnvironmentCheckName(finding.check) << ": " << finding.detail);
        CHECK(finding.verdict == EnvironmentVerdict::kWarning);
    }
    CHECK(Find(findings, EnvironmentCheck::kSanitizer).detail
          == "built with the address and memory sanitizer");
    CHECK(Find(findings, EnvironmentCheck::kFrequencyGovernor).detail
          == "CPU 1 uses the powersave governor (2 CPUs are not on "
             "performance)");
    CHECK(Find(findings, EnvironmentCheck::kPinning).detail
          == "the thread is not pinned and may run on 3 CPUs");
}

TEST_CASE("What cannot be read is unknown",
          "[canonique][benchmark][environment]")
{
    const IsolatedFilesystem files;
    FixedAffinity affinity({}, PinStatus::kUnsupported);
    const std::filesystem::path &root = files.Root();
    const auto directory = GENERATE_COPY(root, std::filesystem::path{});

    const auto findings
        = Canonique::Catch3::Detail::AuditEnvironment(BuildFacts{},
                                                      directory,
                                                      affinity);

    REQUIRE(findings.size() == kCheckCount);
    for (const auto &finding : findings)
    {
        INFO(EnvironmentCheckName(finding.check) << ": " << finding.detail);
        CHECK(finding.verdict == EnvironmentVerdict::kUnknown);
    }
    CHECK(Find(findings, EnvironmentCheck::kPinning).detail
          == "this system cannot pin a thread");
}

TEST_CASE("One unknown sanitizer keeps the others from passing",
          "[canonique][benchmark][environment]")
{
    const IsolatedFilesystem files;
    BuildFacts build = ReleaseBuild();
    build.threadSanitizer.reset();
    FixedAffinity affinity({ 0 });

    const auto unknown
        = Canonique::Catch3::Detail::AuditEnvironment(build,
                                                      files.Root(),
                                                      affinity);
    build.memorySanitizer = true;
    const auto warned
        = Canonique::Catch3::Detail::AuditEnvironment(build,
                                                      files.Root(),
                                                      affinity);

    CHECK(Find(unknown, EnvironmentCheck::kSanitizer).verdict
          == EnvironmentVerdict::kUnknown);
    CHECK(Find(warned, EnvironmentCheck::kSanitizer).verdict
          == EnvironmentVerdict::kWarning);
}

TEST_CASE("The governor is read for the CPUs of the thread",
          "[canonique][benchmark][environment]")
{
    const IsolatedFilesystem files;
    files.WriteFile("cpu0/cpufreq/scaling_governor", "powersave\n");
    files.WriteFile("cpu1/cpufreq/scaling_governor", "performance\n");
    const auto check = EnvironmentCheck::kFrequencyGovernor;

    CHECK(AuditOne(files, check, { 1 }).verdict == EnvironmentVerdict::kOk);
    CHECK(AuditOne(files, check, { 0 }).verdict
          == EnvironmentVerdict::kWarning);
    // CPU 2 has no file: the rest cannot vouch for it.
    CHECK(AuditOne(files, check, { 1, 2 }).verdict
          == EnvironmentVerdict::kUnknown);
    CHECK(AuditOne(files, check, { 0, 2 }).verdict
          == EnvironmentVerdict::kWarning);
}

TEST_CASE("Without the CPUs of the thread every listed CPU counts",
          "[canonique][benchmark][environment]")
{
    const IsolatedFilesystem files;
    files.WriteFile("cpu0/cpufreq/scaling_governor", "performance\n");
    files.WriteFile("cpu10/cpufreq/scaling_governor", "powersave\n");
    // Neither of these is a CPU.
    files.WriteFile("cpufreq/boost", "0\n");
    files.WriteFile("cpuidle/current_driver", "none\n");
    FixedAffinity affinity({}, PinStatus::kPermissionDenied);

    const auto findings
        = Canonique::Catch3::Detail::AuditEnvironment(ReleaseBuild(),
                                                      files.Root(),
                                                      affinity);

    CHECK(Find(findings, EnvironmentCheck::kFrequencyGovernor).detail
          == "CPU 10 uses the powersave governor");
    CHECK(Find(findings, EnvironmentCheck::kPinning).detail
          == "the CPUs of the thread cannot be read");
}

TEST_CASE("Turbo is read from whichever switch the driver has",
          "[canonique][benchmark][environment]")
{
    struct Case
    {
        std::string file;
        std::string content;
        EnvironmentVerdict verdict = EnvironmentVerdict::kUnknown;
    };
    const auto turbo = GENERATE(
        Case{ "intel_pstate/no_turbo", "0\n", EnvironmentVerdict::kWarning },
        Case{ "intel_pstate/no_turbo", "1\n", EnvironmentVerdict::kOk },
        Case{ "cpufreq/boost", "0\n", EnvironmentVerdict::kOk },
        Case{ "cpufreq/boost", "1\n", EnvironmentVerdict::kWarning },
        Case{ "cpu0/cpufreq/boost", "0\n", EnvironmentVerdict::kOk },
        Case{ "cpu0/cpufreq/boost", "1\n", EnvironmentVerdict::kWarning },
        Case{ "cpufreq/boost", "maybe\n", EnvironmentVerdict::kUnknown },
        Case{ "cpufreq/boost", "", EnvironmentVerdict::kUnknown });
    const IsolatedFilesystem files;
    files.WriteFile(turbo.file, turbo.content);

    INFO(turbo.file << " holds " << turbo.content);
    CHECK(AuditOne(files, EnvironmentCheck::kTurbo).verdict == turbo.verdict);
}

TEST_CASE("Turbo is off only when every CPU says so",
          "[canonique][benchmark][environment]")
{
    const auto check = EnvironmentCheck::kTurbo;
    const IsolatedFilesystem files;
    files.WriteFile("cpu0/cpufreq/boost", "0\n");
    CHECK(AuditOne(files, check, { 0, 1 }).verdict
          == EnvironmentVerdict::kUnknown);
    files.WriteFile("cpu1/cpufreq/boost", "0\n");
    CHECK(AuditOne(files, check, { 0, 1 }).verdict == EnvironmentVerdict::kOk);
    files.WriteFile("cpu2/cpufreq/boost", "1\n");
    CHECK(AuditOne(files, check, { 0, 1, 2, 3 }).verdict
          == EnvironmentVerdict::kWarning);
}

TEST_CASE("The build facts describe this file",
          "[canonique][benchmark][environment]")
{
    const BuildFacts facts = CurrentBuildFacts();

#if defined(NDEBUG)
    CHECK(facts.assertions == false);
#else
    CHECK(facts.assertions == true);
#endif
#if defined(__OPTIMIZE__)
    CHECK(facts.optimized == true);
#elif defined(__GNUC__)
    CHECK(facts.optimized == false);
#endif
#if defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER)
    CHECK(facts.addressSanitizer.has_value());
#endif
}

TEST_CASE("The audit of this machine reports every check",
          "[canonique][benchmark][environment]")
{
    const auto findings = AuditEnvironment();

    REQUIRE(findings.size() == kCheckCount);
    for (std::size_t index = 0; index < findings.size(); ++index)
    {
        CHECK(static_cast<std::size_t>(findings[index].check) == index);
        CHECK_FALSE(findings[index].detail.empty());
    }
#if !defined(__linux__)
    CHECK(Find(findings, EnvironmentCheck::kFrequencyGovernor).verdict
          == EnvironmentVerdict::kUnknown);
#endif
}

TEST_CASE("Checks and verdicts have names",
          "[canonique][benchmark][environment]")
{
    CHECK(EnvironmentCheckName(EnvironmentCheck::kFrequencyGovernor)
          == "frequency governor");
    CHECK(EnvironmentCheckName(EnvironmentCheck::kPinning) == "pinning");
    CHECK(EnvironmentVerdictName(EnvironmentVerdict::kUnknown) == "unknown");
    CHECK(EnvironmentVerdictName(EnvironmentVerdict::kWarning) == "warning");
}
