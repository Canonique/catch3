// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// The audit of the conditions a benchmark runs under: how it was compiled and
/// how the machine is set up. It returns findings and prints nothing.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Instrumented code calls into a runtime, which is how a program with coverage
// can be told from one without where no macro says it. A weak reference is
// null when nothing brought the runtime in. The references have to come from
// the program's own file: a shared library would see only its own runtime.
#if defined(__ELF__) && (defined(__GNUC__) || defined(__clang__))
#    define CATCH3_INTERNAL_WEAK_RUNTIMES
// NOLINTBEGIN(bugprone-reserved-identifier): the runtimes' own names
extern "C"
{
    // GCC's coverage and profiles.
    void
    __gcov_exit() __attribute__((weak));
    // Clang's --coverage.
    void
    llvm_gcov_init() __attribute__((weak));
    // Clang's source-based coverage and profiles.
    int
    __llvm_profile_write_file() __attribute__((weak));
}
// NOLINTEND(bugprone-reserved-identifier)
#endif

namespace Canonique::Catch3
{
    /// What one finding is about.
    enum class EnvironmentCheck : std::uint8_t
    {
        /// The compiler optimized the code.
        kOptimization,
        /// assert() is switched off.
        kAssertions,
        /// No address, thread or memory sanitizer.
        kSanitizer,
        /// No sanitizer for undefined behavior.
        kUndefinedBehaviorSanitizer,
        /// No coverage or profile instrumentation.
        kCoverage,
        /// The CPU frequency governor of Linux is "performance".
        kFrequencyGovernor,
        /// No two hardware threads share a core.
        kSimultaneousMultithreading,
        /// The processor does not raise its frequency for a while.
        kTurbo,
        /// The thread is pinned to one CPU.
        kPinning,
    };

    /// What a finding says.
    enum class EnvironmentVerdict : std::uint8_t
    {
        /// The condition does not disturb measurements.
        kOk,
        /// The condition makes measurements slower or noisier.
        kWarning,
        /// It could not be read. It may be either.
        kUnknown,
    };

    /// The check as a lower-case phrase, such as "frequency governor".
    [[nodiscard]] std::string_view
    EnvironmentCheckName(EnvironmentCheck check) noexcept;

    /// The verdict as a lower-case word, such as "unknown".
    [[nodiscard]] std::string_view
    EnvironmentVerdictName(EnvironmentVerdict verdict) noexcept;

    /// One condition and what was read about it.
    struct EnvironmentFinding final
    {
        EnvironmentCheck check = EnvironmentCheck::kOptimization;
        EnvironmentVerdict verdict = EnvironmentVerdict::kUnknown;
        /// A short sentence without a period, such as "CPU 0 uses the
        /// powersave governor".
        std::string detail;
    };

    /// How a translation unit was compiled. A member is empty when the
    /// compiler does not say.
    struct BuildFacts final
    {
        std::optional<bool> optimized;
        std::optional<bool> assertions;
        std::optional<bool> addressSanitizer;
        std::optional<bool> threadSanitizer;
        std::optional<bool> memorySanitizer;
        std::optional<bool> undefinedBehaviorSanitizer;
        /// Coverage or profile instrumentation.
        std::optional<bool> coverage;
    };

    namespace Detail
    {
        /// Whether the caller is linked with a runtime that writes coverage
        /// or profile data; nothing where that cannot be told.
        [[nodiscard]] static inline std::optional<bool>
        CoverageRuntimeLinked() noexcept
        {
#if defined(CATCH3_INTERNAL_WEAK_RUNTIMES)
            return &__gcov_exit != nullptr || &llvm_gcov_init != nullptr
                   || &__llvm_profile_write_file != nullptr;
#else
            return std::nullopt;
#endif
        }
    } // namespace Detail

    /// How the file that calls this was compiled. Other files of the program
    /// may differ. It is `static` so that every file gets its own.
    [[nodiscard]] static inline BuildFacts
    CurrentBuildFacts() noexcept
    {
        BuildFacts facts;
#if defined(__GNUC__) || defined(__clang__)
#    if defined(__OPTIMIZE__)
        facts.optimized = true;
#    else
        facts.optimized = false;
#    endif
#elif defined(_MSC_VER) && defined(_DEBUG)
        // MSVC does not say whether it optimizes. Its debug runtime is not
        // what anyone ships.
        facts.optimized = false;
#endif
#if defined(NDEBUG)
        facts.assertions = false;
#else
        facts.assertions = true;
#endif

#if defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER)
        facts.addressSanitizer = false;
        facts.threadSanitizer = false;
        facts.memorySanitizer = false;
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_HWADDRESS__)
        facts.addressSanitizer = true;
#endif
#if defined(__SANITIZE_THREAD__)
        facts.threadSanitizer = true;
#endif
#if defined(__has_feature)
#    if __has_feature(address_sanitizer) || __has_feature(hwaddress_sanitizer)
        facts.addressSanitizer = true;
#    endif
#    if __has_feature(thread_sanitizer)
        facts.threadSanitizer = true;
#    endif
#    if __has_feature(memory_sanitizer)
        facts.memorySanitizer = true;
#    endif
#endif

        // Only Clang says it; GCC compiles with -fsanitize=undefined in
        // silence, and MSVC has no such sanitizer.
#if defined(__clang__)
#    if __has_feature(undefined_behavior_sanitizer)
        facts.undefinedBehaviorSanitizer = true;
#    else
        facts.undefinedBehaviorSanitizer = false;
#    endif
#elif defined(_MSC_VER)
        facts.undefinedBehaviorSanitizer = false;
#endif

#if defined(__LLVM_INSTR_PROFILE_GENERATE)
        facts.coverage = true;
#else
        facts.coverage = Detail::CoverageRuntimeLinked();
#endif
        return facts;
    }

    /// Audit how the caller was compiled and how the machine is set up, as
    /// seen by the calling thread: one finding for each EnvironmentCheck, in
    /// the order of the enumerators. The governor, multithreading and turbo
    /// are read on Linux only.
    [[nodiscard]] std::vector<EnvironmentFinding>
    AuditEnvironment(const BuildFacts &build = CurrentBuildFacts());
} // namespace Canonique::Catch3

#undef CATCH3_INTERNAL_WEAK_RUNTIMES
