// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// The engine behind Bench and BenchGroup. Tests replace what it takes from the
// machine, so that the order of the epochs, the arithmetic and the failures can
// be tried without measuring time. Not part of the interface.

#include <Canonique/Catch3/Benchmark/Bench.hpp>
#include <Canonique/Catch3/Benchmark/Settings.hpp>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "../Progmasoft/Runner/Json.hpp"

namespace Canonique::Catch3::Detail
{
    /// What a run takes from the machine. The defaults are the real ones.
    class BenchSystem
    {
    public:
        BenchSystem() = default;
        BenchSystem(const BenchSystem &) = delete;
        BenchSystem(BenchSystem &&) = delete;
        BenchSystem &
        operator=(const BenchSystem &) = delete;
        BenchSystem &
        operator=(BenchSystem &&) = delete;
        virtual ~BenchSystem();

        /// The clock of every measurement, read from every measuring thread.
        [[nodiscard]] virtual BenchmarkClock &
        Clock() noexcept = 0;

        /// Start the random numbers of a run.
        virtual void
        Seed(std::uint64_t seed) noexcept;

        /// A random number in [0, bound), for the order of the candidates.
        [[nodiscard]] virtual std::uint64_t
        Below(std::uint64_t bound) noexcept;

        /// The costs to take off, or nothing to calibrate the clock.
        [[nodiscard]] virtual std::optional<ClockCalibration>
        Calibration();

        /// Counters for the calling thread. Threads that measure together call
        /// it at the same time.
        [[nodiscard]] virtual std::unique_ptr<ThreadCounters>
        OpenCounters();

        /// A budget was judged. By default an assertion of the running test
        /// case, and nothing outside of one.
        virtual void
        Report(const BenchLine &line, bool passed, std::string message);

        /// What the command line and catch3.json say; by default nothing.
        [[nodiscard]] virtual const BenchSettings &
        Settings() const noexcept;

        /// Keep the calling thread on `cpu` for as long as the returned object
        /// lives.
        [[nodiscard]] virtual std::shared_ptr<void>
        Pin(int cpu);

        /// The audit of the environment; by default empty.
        [[nodiscard]] virtual std::vector<EnvironmentFinding>
        Audit(const BuildFacts &build);

        /// A run ended. By default nothing is done with its report.
        virtual void
        Publish(const BenchReport &report);

    private:
        BenchmarkRandom random_{ 0 };
    };

    /// The real machine.
    class SteadyBenchSystem final: public BenchSystem
    {
    public:
        [[nodiscard]] BenchmarkClock &
        Clock() noexcept override;

        /// Those of the process, as UseBenchSettings set them.
        [[nodiscard]] const BenchSettings &
        Settings() const noexcept override;

        [[nodiscard]] std::shared_ptr<void>
        Pin(int cpu) override;

        [[nodiscard]] std::vector<EnvironmentFinding>
        Audit(const BuildFacts &build) override;

        /// Hand the report to the observer of SetBenchObserver.
        void
        Publish(const BenchReport &report) override;

    private:
        SteadyBenchmarkClock clock_;
    };

    /// Give Bench and BenchGroup these settings from now on. Call it while no
    /// benchmark runs.
    void
    UseBenchSettings(const BenchSettings &settings) noexcept;

    using BenchObserver = std::function<void(const BenchReport &)>;

    /// Who is told of every run on the real machine; empty for nobody.
    void
    SetBenchObserver(BenchObserver observer);

    /// Why a time of this status says nothing; empty for kOk.
    [[nodiscard]] std::string
    BenchTimeReason(BenchTimeStatus status);

    /// One run of a Bench or BenchGroup as an element of "benchmarks" in a
    /// catch3-bench document, without its "test".
    [[nodiscard]] Progmasoft::Catch3::Runner::JsonValue
    BenchEntryJson(const BenchReport &report);

    /// The members of a result that say its time and what it means.
    void
    SetBenchTimeMembers(Progmasoft::Catch3::Runner::JsonValue &result,
                        const BenchResult &from);

    /// The members "comparison" or "comparisonReason" of a result.
    void
    SetBenchComparisonMembers(Progmasoft::Catch3::Runner::JsonValue &result,
                              const BenchResult &from);

    /// The seed of an entry, which is text there.
    [[nodiscard]] std::uint64_t
    ParseBenchSeed(std::string_view text) noexcept;

    /// One entry for each benchmark of a test case that ran in several
    /// processes: `processes[i]` holds the entries of process i in the order
    /// they ran.
    [[nodiscard]] std::vector<Progmasoft::Catch3::Runner::JsonValue>
    PoolBenchEntries(
        const std::vector<std::vector<Progmasoft::Catch3::Runner::JsonValue>>
            &processes);

    /// The "platform" of a catch3-bench document: the machine, the compiler
    /// and the build.
    [[nodiscard]] Progmasoft::Catch3::Runner::JsonValue
    BenchPlatformJson();

    /// The options of a run: `options`, as the builder has them, with what
    /// was typed on the command line on top.
    [[nodiscard]] BenchOptions
    ResolveBenchOptions(BenchOptions options, const BenchSettings &settings);

    /// Put 0 to size - 1 into `order` in a random order (Fisher and Yates).
    void
    ShuffleBenchOrder(std::vector<std::size_t> &order, BenchSystem &system);

    /// A point that a fixed number of threads reach before any of them goes on.
    /// They spin, so that they leave it at nearly the same time, and yield when
    /// that takes long, as it does with more threads than processors.
    class BenchBarrier final
    {
    public:
        explicit BenchBarrier(std::size_t count) noexcept
            : count_(count)
        {}

        void
        Wait() noexcept;

    private:
        std::size_t count_;
        std::atomic<std::size_t> waiting_{ 0 };
        std::atomic<std::uint64_t> round_{ 0 };
    };

    /// Where the threads of an epoch wait until the last of them has finished
    /// its timed loop. What follows a loop, tearing down the states above all,
    /// would otherwise take the processor and its caches from loops that are
    /// still timed. They sleep here for the same reason.
    class BenchFinish final
    {
    public:
        explicit BenchFinish(std::size_t count) noexcept
            : count_(count)
        {}

        void
        Wait() noexcept;

    private:
        std::size_t count_;
        std::size_t waiting_ = 0;
        std::uint64_t round_ = 0;
        std::mutex mutex_;
        std::condition_variable all_;
    };

    /// Runs epochs on the calling thread, or, with `threads`, on threads of its
    /// own that live as long as it does. Use it from the thread that made it.
    class BenchExecutor final
    {
    public:
        /// `pattern` is what every context starts from.
        BenchExecutor(BenchSystem &system,
                      const BenchContext &pattern,
                      std::optional<std::size_t> threads,
                      bool counters);
        BenchExecutor(const BenchExecutor &) = delete;
        BenchExecutor &
        operator=(const BenchExecutor &) = delete;
        BenchExecutor(BenchExecutor &&) = delete;
        BenchExecutor &
        operator=(BenchExecutor &&) = delete;
        ~BenchExecutor();

        /// One epoch of `body`, as every thread saw it. Throws what the body
        /// threw, that of the lowest thread, after all threads are done, and
        /// std::logic_error when the body measured nothing.
        [[nodiscard]] const std::vector<BenchContext> &
        Run(BenchRunnable &body, std::uint64_t iterations);

    private:
        struct Pool;

        /// The loop of one thread. It gets the pool itself, since pool_ is
        /// already empty while the pool ends the threads.
        void
        Serve(Pool &pool, std::size_t index) noexcept;

        void
        RunOne(BenchContext &context, BenchRunnable &body, std::size_t index);

        BenchSystem *system_;
        BenchContext pattern_;
        bool wantsCounters_;
        std::vector<BenchContext> contexts_;
        std::vector<std::unique_ptr<ThreadCounters>> counters_;
        std::unique_ptr<Pool> pool_;
    };

    /// What one counter added up to.
    struct BenchCounterTally final
    {
        double sum = 0.0;
        std::uint64_t iterations = 0;
        std::size_t loops = 0;
        CounterStatus failure = CounterStatus::kNotStarted;
        CounterScope scope = CounterScope::kThread;
        bool includesKernel = false;
        double countedFraction = 1.0;
    };

    /// What the measured epochs of one candidate added up to.
    struct BenchTally final
    {
        std::vector<double> samples;
        std::vector<std::vector<double>> threadSamples;
        /// Iterations per second of all threads together, of each epoch whose
        /// loops took long enough to tell.
        std::vector<double> throughputs;
        std::uint64_t totalIterations = 0;
        std::size_t withinOverhead = 0;
        std::size_t belowResolution = 0;
        std::uint64_t allocations = 0;
        std::uint64_t frees = 0;
        std::uint64_t bytes = 0;
        std::uint64_t peakLiveBytes = 0;
        bool allocationsUnknown = false;
        bool peakUnknown = false;
        std::array<BenchCounterTally, kCounterCount> counters{};
        /// Of the loops that counted both over the same time.
        double instructions = 0.0;
        double cycles = 0.0;
    };

    /// Add one epoch, as the executor returned it.
    void
    TallyBenchEpoch(BenchTally &tally,
                    const std::vector<BenchContext> &threads,
                    const ClockCalibration &calibration);

    /// Turn a tally into the numbers of `result`, which has its name and its
    /// iterations already.
    void
    FinishBenchResult(BenchResult &result,
                      BenchTally &&tally,
                      const BenchOptions &options,
                      const ClockCalibration &calibration,
                      std::optional<std::size_t> threads,
                      bool tracked);

    /// Compare every candidate of a group with its baseline.
    void
    CompareBenchCell(BenchCell &cell, const BenchOptions &options, bool group);

    /// Fill in the scaling of cells that differ only in their threads.
    void
    ScaleBenchCells(BenchCell *first, std::size_t count);

    /// Hold every result of the cell against the budgets and report each.
    void
    JudgeBenchCell(BenchCell &cell,
                   const BenchOptions &options,
                   const std::string &benchmark,
                   BenchSystem &system);
} // namespace Canonique::Catch3::Detail
