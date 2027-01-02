// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Canonique/Catch3/Detail/ConcurrencyPrimitives.hpp>
#include <Progmasoft/Catch3/Internal/AssertionHandler.hpp>
#include <Progmasoft/Catch3/Internal/SourceLineInfo.hpp>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Canonique::Catch3
{
    /// Compile-time detection of ThreadSanitizer instrumentation.
    [[nodiscard]] constexpr bool
    IsThreadSanitizerActive() noexcept
    {
#if defined(__SANITIZE_THREAD__)
        return true;
#elif defined(__has_feature) && !defined(__CPPCHECK__)
#    if __has_feature(thread_sanitizer)
        return true;
#    else
        return false;
#    endif
#else
        return false;
#endif
    }

    /// Exploration strategy for deterministic interleaving tests.
    enum class ExplorationStrategy : std::uint8_t
    {
        /// Systematic depth-first search over distinct interleavings up to
        /// `maxPreemptions` context switches (CHESS-style context bounding).
        kBoundedPreemptionDfs = 0,
        /// Deterministic seeded Probabilistic Concurrency Testing (PCT) with
        /// random initial thread priorities and `bugDepth - 1` priority drops.
        kPctRandom = 1,
        /// Replays a single exact `replayTrace` sequence of thread indices.
        kReplayTrace = 2,
    };

    /// Classification of defects found during concurrency exploration.
    enum class ConcurrencyDefectKind : std::uint8_t
    {
        kNone = 0,
        kDeadlock = 1,
        kDataRace = 2,
        kLivelock = 3,
        kInvariantViolation = 4,
        kThreadException = 5,
        kLockMisuse = 6,
    };

    /// Returns a stable human-readable name for a `ConcurrencyDefectKind`.
    [[nodiscard]] std::string_view
    ToString(ConcurrencyDefectKind kind) noexcept;

    /// Configuration for `ExploreInterleavings`.
    struct ConcurrencyOptions final
    {
        ExplorationStrategy strategy
            = ExplorationStrategy::kBoundedPreemptionDfs;
        /// Maximum number of voluntary/forced preemptions per schedule in
        /// `kBoundedPreemptionDfs` mode.
        std::size_t maxPreemptions = 2;
        /// Bug-depth parameter (`d`) for `kPctRandom` mode (`>= 1`).
        std::size_t bugDepth = 2;
        /// Upper bound on total schedules explored before stopping.
        std::size_t maxSchedules = 256;
        /// Maximum scheduling decisions in one schedule before flagging
        /// `ConcurrencyDefectKind::kLivelock`.
        std::size_t maxStepsPerSchedule = 2000;
        /// Deterministic root seed for `kPctRandom` mode.
        std::uint64_t seed = 0xC47C430000000001ULL;
        /// Exact thread-choice sequence used when `strategy == kReplayTrace`.
        std::vector<std::size_t> replayTrace;
        /// Stop exploration immediately on the first detected defect.
        bool stopOnFirstDefect = true;
    };

    /// Structured outcome of a deterministic concurrency exploration run.
    struct ConcurrencyResult final
    {
        bool passed = true;
        ConcurrencyDefectKind defect = ConcurrencyDefectKind::kNone;
        std::size_t schedulesExplored = 0;
        std::size_t failingSchedule = 0;
        std::uint64_t replaySeed = 0;
        std::vector<std::size_t> failingTrace;
        std::string message;
        bool exhaustive = false;

        [[nodiscard]] explicit
        operator bool() const noexcept
        {
            return passed;
        }
    };

    /// Formats a schedule trace (`[0, 1, 0, ...]`) for diagnostics and replay.
    [[nodiscard]] std::string
    FormatScheduleTrace(const std::vector<std::size_t> &trace);

    /// Formats a complete human-readable report for a `ConcurrencyResult`.
    [[nodiscard]] std::string
    DescribeConcurrencyResult(const ConcurrencyResult &result);

    namespace Detail
    {
        void
        ReportConcurrencyAssertionResult(
            const char *macroName,
            const Catch::SourceLineInfo &line,
            const char *expression,
            Catch::ResultDisposition::Flags disposition,
            const ConcurrencyResult &result);
    } // namespace Detail

    /// Builder passed to each schedule's setup callback so a model registers
    /// its concurrent threads and optional post-schedule invariant.
    class ConcurrencyModel final
    {
    public:
        struct ThreadSpec final
        {
            std::string name;
            std::function<void()> body;
        };

        struct InvariantSpec final
        {
            std::string description;
            std::function<bool()> predicate;
        };

        /// Registers a concurrent thread body for this schedule.
        void
        Thread(std::function<void()> body);

        /// Registers a named concurrent thread body for clearer diagnostics.
        void
        Thread(std::string name, std::function<void()> body);

        /// Registers a post-schedule invariant checked after all threads
        /// finish without deadlocks, races, or exceptions.
        void
        Invariant(std::function<bool()> predicate,
                  std::string description = "invariant failed");

        /// Registers a post-schedule assertion callback (may throw when
        /// exceptions are enabled to signal an invariant violation).
        void
        Verify(std::function<void()> verifier);

        [[nodiscard]] const std::vector<ThreadSpec> &
        Threads() const noexcept
        {
            return threads_;
        }

        [[nodiscard]] const std::vector<InvariantSpec> &
        Invariants() const noexcept
        {
            return invariants_;
        }

        [[nodiscard]] const std::vector<std::function<void()>> &
        Verifiers() const noexcept
        {
            return verifiers_;
        }

    private:
        std::vector<ThreadSpec> threads_;
        std::vector<InvariantSpec> invariants_;
        std::vector<std::function<void()>> verifiers_;
    };

    /// Explores thread interleavings of `modelBuilder` according to `options`.
    [[nodiscard]] ConcurrencyResult
    ExploreInterleavings(
        const std::function<void(ConcurrencyModel &)> &modelBuilder,
        const ConcurrencyOptions &options = {});

    /// Replays a single schedule trace produced by a previous failing
    /// `ConcurrencyResult`.
    [[nodiscard]] ConcurrencyResult
    ReplayInterleaving(
        const std::function<void(ConcurrencyModel &)> &modelBuilder,
        const std::vector<std::size_t> &trace,
        std::size_t maxSteps = 2000);

    /// Configuration for real multi-thread stress testing (complementary to
    /// deterministic exploration, designed to run cleanly under
    /// ThreadSanitizer).
    struct StressOptions final
    {
        std::size_t iterations = 200;
        std::size_t threads = 4;
        std::uint64_t seed = 0xC47C435700000001ULL;
        std::chrono::milliseconds timeout{ 10000 };
        bool stopOnFirstFailure = true;
        /// Automatically cap iteration count when compiled under
        /// ThreadSanitizer to keep instrumented CI runs fast.
        std::size_t maxIterationsUnderTsan = 40;
    };

    /// Outcome of `RunConcurrencyStress`.
    struct StressResult final
    {
        bool passed = true;
        std::size_t iterationsRun = 0;
        std::size_t failedIteration = 0;
        bool timedOut = false;
        bool threadSanitizerActive = IsThreadSanitizerActive();
        std::chrono::nanoseconds elapsed{ 0 };
        std::string failureMessage;

        [[nodiscard]] explicit
        operator bool() const noexcept
        {
            return passed;
        }
    };

    /// Runs `options.iterations` concurrent trials using genuine OS threads
    /// synchronized at a start barrier per iteration.
    [[nodiscard]] StressResult
    RunConcurrencyStress(
        const std::function<void(std::size_t iteration,
                                 std::size_t threadIndex,
                                 std::uint64_t seed)> &worker,
        const std::function<bool(std::size_t iteration)> &invariant = {},
        const StressOptions &options = {});

    /// Overload with per-iteration state factory: constructs `State` once per
    /// iteration, runs `worker(state, threadIndex, seed)` concurrently on real
    /// threads, and evaluates `invariant(state)` after joining.
    template<typename StateFactory, typename Worker, typename InvariantFn>
    [[nodiscard]] StressResult
    RunConcurrencyStressWithState(StateFactory &&makeState,
                                  Worker &&worker,
                                  InvariantFn &&invariant,
                                  const StressOptions &options = {})
    {
        using State = std::decay_t<std::invoke_result_t<StateFactory>>;
        auto statePtr = std::make_shared<std::optional<State>>();
        const std::size_t effectiveThreads
            = options.threads == 0 ? 1 : options.threads;
        std::atomic<std::size_t> initIteration{ static_cast<std::size_t>(-1) };
        std::mutex initMutex;

        StressOptions adjusted = options;
        adjusted.threads = effectiveThreads;

        return RunConcurrencyStress(
            [&makeState, &worker, &statePtr, &initIteration, &initMutex](
                std::size_t iteration,
                std::size_t threadIndex,
                std::uint64_t seed) {
                {
                    std::scoped_lock<std::mutex> guard(initMutex);
                    if (initIteration.load(std::memory_order_relaxed)
                        != iteration)
                    {
                        statePtr->emplace(makeState());
                        initIteration.store(iteration,
                                            std::memory_order_relaxed);
                    }
                }
                worker(**statePtr, threadIndex, seed);
            },
            [&invariant, &statePtr](std::size_t) -> bool {
                return static_cast<bool>(invariant(**statePtr));
            },
            adjusted);
    }
} // namespace Canonique::Catch3

#define CATCH3_CONCURRENCY_CHECK(resultExpr)                                   \
    ::Canonique::Catch3::Detail::ReportConcurrencyAssertionResult(             \
        "CATCH3_CONCURRENCY_CHECK",                                            \
        CATCH_INTERNAL_LINEINFO,                                               \
        #resultExpr,                                                           \
        ::Catch::ResultDisposition::ContinueOnFailure,                         \
        (resultExpr))

#define CATCH3_CONCURRENCY_REQUIRE(resultExpr)                                 \
    ::Canonique::Catch3::Detail::ReportConcurrencyAssertionResult(             \
        "CATCH3_CONCURRENCY_REQUIRE",                                          \
        CATCH_INTERNAL_LINEINFO,                                               \
        #resultExpr,                                                           \
        ::Catch::ResultDisposition::Normal,                                    \
        (resultExpr))
