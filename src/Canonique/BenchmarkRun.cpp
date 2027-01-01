// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The scheduler. The candidates of a cell take turns in rounds: each round
// runs one epoch of every candidate, in an order drawn anew. So a machine that
// slows down or speeds up while they run does so for all of them alike.

#include <Progmasoft/Catch3/Internal/Enforce.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "BenchmarkEngine.hpp"

namespace Canonique::Catch3::Detail
{
    namespace
    {
        /// Rounds before the time and the precision may end a cell.
        constexpr std::size_t kMinimumEpochs = 20;
        constexpr std::size_t kMaximumEpochs = 1000;
        /// Rounds between two looks at the precision, which cost a bootstrap.
        constexpr std::size_t kPrecisionInterval = 10;
        constexpr std::size_t kPrecisionResamples = 1000;
        /// The most iterations the search for the size of an epoch tries.
        constexpr std::uint64_t kMaximumFoundIterations = 1000000000;
        constexpr double kEpochNanoseconds = 1e6;
        /// An epoch of at least this many steps of the clock is quantized by
        /// no more than 0.1%.
        constexpr double kResolutionSteps = 1000.0;

        struct Contender final
        {
            BenchRunnable *body = nullptr;
            std::uint64_t iterations = 1;
            BenchTally tally;
        };

        /// The longest loop of the threads of one epoch.
        [[nodiscard]] double
        LongestLoop(const std::vector<BenchContext> &threads) noexcept
        {
            std::int64_t longest = 0;
            for (const auto &thread : threads)
            {
                longest
                    = std::max(longest, thread.epoch.end - thread.epoch.start);
            }
            return static_cast<double>(longest);
        }

        /// How many iterations make an epoch last about `target`
        /// nanoseconds. A body that builds its states ahead is held to
        /// maximumBatch().
        [[nodiscard]] std::uint64_t
        FindIterations(BenchExecutor &executor,
                       BenchRunnable &body,
                       const BenchOptions &options,
                       double target)
        {
            std::uint64_t iterations = 1;
            std::uint64_t limit = kMaximumFoundIterations;
            for (;;)
            {
                const auto &threads = executor.Run(body, iterations);
                for (const auto &thread : threads)
                {
                    if (thread.epoch.batched)
                    {
                        limit = std::min(limit, options.maximumBatch);
                    }
                }
                if (iterations >= limit)
                {
                    return limit;
                }
                const double elapsed = LongestLoop(threads);
                if (elapsed >= target)
                {
                    return iterations;
                }
                // Aim a little past the target, in steps of 2 to 10 times, so
                // that one odd time does not decide.
                const double factor
                    = elapsed > 0.0
                          ? std::clamp(1.2 * target / elapsed, 2.0, 10.0)
                          : 10.0;
                const double next
                    = std::ceil(static_cast<double>(iterations) * factor);
                iterations = next < static_cast<double>(limit)
                                 ? static_cast<std::uint64_t>(next)
                                 : limit;
            }
        }

        /// The contenders that take turns: all of them, or one at a time.
        using Turn = std::vector<Contender *>;

        /// One epoch of every contender, in a random order.
        void
        RunRound(BenchExecutor &executor,
                 const Turn &contenders,
                 BenchSystem &system,
                 const ClockCalibration *calibration)
        {
            std::vector<std::size_t> order(contenders.size());
            ShuffleBenchOrder(order, system);
            for (const std::size_t index : order)
            {
                Contender &contender = *contenders[index];
                const auto &threads
                    = executor.Run(*contender.body, contender.iterations);
                // A warm-up round is not kept.
                if (calibration != nullptr)
                {
                    TallyBenchEpoch(contender.tally, threads, *calibration);
                }
            }
        }

        /// Whether the median of every contender is as precise as asked.
        [[nodiscard]] bool
        AllPrecise(const Turn &contenders, const BenchOptions &options)
        {
            BootstrapOptions bootstrap;
            bootstrap.confidence = options.confidence;
            bootstrap.resamples = kPrecisionResamples;
            bootstrap.seed = options.seed;
            return std::all_of(
                contenders.begin(),
                contenders.end(),
                [&](const Contender *contender) {
                    const auto interval
                        = BootstrapInterval(contender->tally.samples,
                                            BootstrapStatistic::kMedian,
                                            bootstrap);
                    return (interval.status == StatisticStatus::kOk
                            || interval.status
                                   == StatisticStatus::kZeroVariance)
                           && interval.estimate > 0.0
                           && interval.upper - interval.lower
                                  <= 2.0 * options.precision
                                         * interval.estimate;
                });
        }

        /// Why no round follows after `rounds` of them and `elapsed`
        /// nanoseconds, or nothing when one does.
        [[nodiscard]] std::optional<BenchStopReason>
        StopAfter(std::size_t rounds,
                  std::int64_t elapsed,
                  const Turn &contenders,
                  const BenchOptions &options)
        {
            if (options.epochs)
            {
                return rounds >= *options.epochs
                           ? std::optional(BenchStopReason::kEpochs)
                           : std::nullopt;
            }
            if (elapsed >= options.maximumTime.count())
            {
                return BenchStopReason::kMaximumTime;
            }
            if (rounds >= kMaximumEpochs)
            {
                return BenchStopReason::kMaximumEpochs;
            }
            if (rounds < kMinimumEpochs
                || elapsed < options.minimumTime.count())
            {
                return std::nullopt;
            }
            if (!(options.precision > 0.0))
            {
                return BenchStopReason::kMinimumTime;
            }
            if ((rounds - kMinimumEpochs) % kPrecisionInterval == 0
                && AllPrecise(contenders, options))
            {
                return BenchStopReason::kPrecision;
            }
            return std::nullopt;
        }

        /// What one cell differs from the others in.
        struct CellKey final
        {
            std::size_t type = 0;
            const std::vector<std::int64_t> *arguments = nullptr;
            std::optional<std::size_t> threads;
            /// The number of the cell in the report.
            std::size_t number = 0;
        };

        [[nodiscard]] BenchCell
        RunCell(const BenchPlan &plan,
                const BenchOptions &options,
                BenchSystem &system,
                const ClockCalibration &calibration,
                const CellKey &key)
        {
            const BenchSettings &settings = system.Settings();
            // Threads inherit the affinity of the one that makes them, so
            // only a thread that measures alone is pinned.
            // It holds the pin for as long as it lives.
            // cppcheck-suppress unreadVariable
            const std::shared_ptr<void> pin = settings.pinCpu && !key.threads
                                                  ? system.Pin(*settings.pinCpu)
                                                  : nullptr;
            const bool tracked
                = options.trackAllocations
                  || std::any_of(
                      options.budgets.begin(),
                      options.budgets.end(),
                      [](const BenchBudget &budget) {
                          return budget.kind
                                 == BenchBudgetKind::kZeroAllocations;
                      });
            BenchContext pattern;
            pattern.clock = &system.Clock();
            pattern.arguments = key.arguments;
            pattern.trackAllocations = tracked;
            BenchExecutor executor(system,
                                   pattern,
                                   key.threads,
                                   options.counters);

            const double target
                = options.epochTime
                      ? static_cast<double>(options.epochTime->count())
                      : std::max(kEpochNanoseconds,
                                 kResolutionSteps * calibration.resolution);
            std::vector<Contender> contenders(plan.entries.size());
            for (std::size_t index = 0; index < contenders.size(); ++index)
            {
                Contender &contender = contenders[index];
                contender.body = plan.entries[index].bodies[key.type].get();
                contender.iterations = options.iterations.value_or(0);
            }

            BenchCell cell;
            if (!plan.types.empty())
            {
                cell.type = plan.types[key.type];
            }
            cell.arguments = *key.arguments;
            cell.threads = key.threads;

            std::vector<Turn> turns(settings.interleave ? 1
                                                        : contenders.size());
            for (std::size_t index = 0; index < contenders.size(); ++index)
            {
                turns[settings.interleave ? 0 : index].push_back(
                    &contenders[index]);
            }
            BenchmarkClock &clock = system.Clock();
            for (const Turn &turn : turns)
            {
                // In the turn of the candidate, so that one that runs alone
                // has nothing of the others around it.
                for (Contender *contender : turn)
                {
                    if (!options.iterations)
                    {
                        contender->iterations = FindIterations(executor,
                                                               *contender->body,
                                                               options,
                                                               target);
                    }
                }
                if (options.warmup.count() > 0)
                {
                    const std::int64_t begin = clock.Now();
                    do
                    {
                        RunRound(executor, turn, system, nullptr);
                    } while (clock.Now() - begin < options.warmup.count());
                }

                // The warm-up ran for as long as it was told, not for a number
                // of rounds. Seeding here makes the order of the measured
                // rounds the same whatever it drew, and whatever the cells
                // before drew.
                system.Seed(options.seed + key.number);

                const std::int64_t begin = clock.Now();
                std::size_t rounds = 0;
                std::optional<BenchStopReason> stop;
                while (!stop)
                {
                    RunRound(executor, turn, system, &calibration);
                    ++rounds;
                    stop
                        = StopAfter(rounds, clock.Now() - begin, turn, options);
                }
                // A candidate that ran alone stopped on its own; the cell
                // tells of the one that took the most epochs.
                if (rounds > cell.epochs)
                {
                    cell.epochs = rounds;
                    cell.stopReason = *stop;
                }
            }

            for (std::size_t index = 0; index < contenders.size(); ++index)
            {
                BenchResult result;
                result.name = plan.entries[index].name;
                result.baseline = plan.entries[index].baseline;
                result.iterations = contenders[index].iterations;
                FinishBenchResult(result,
                                  std::move(contenders[index].tally),
                                  options,
                                  calibration,
                                  key.threads,
                                  tracked);
                cell.results.push_back(std::move(result));
            }
            CompareBenchCell(cell, options, plan.group);
            return cell;
        }

        /// --bench-strict: any finding that disturbs measurements fails the
        /// running test case. What cannot be read does not.
        void
        JudgeBenchEnvironment(const BenchReport &report,
                              const BenchLine &line,
                              BenchSystem &system)
        {
            std::string found;
            for (const EnvironmentFinding &finding : report.environment)
            {
                if (finding.verdict != EnvironmentVerdict::kWarning)
                {
                    continue;
                }
                found += found.empty() ? "" : "; ";
                found += EnvironmentCheckName(finding.check);
                found += ": " + finding.detail;
            }
            if (!found.empty())
            {
                system.Report(line,
                              false,
                              "benchmark \"" + report.name
                                  + "\": --bench-strict, and the environment "
                                    "disturbs measurements: "
                                  + found);
            }
        }
    } // namespace

    void
    ShuffleBenchOrder(std::vector<std::size_t> &order, BenchSystem &system)
    {
        for (std::size_t index = 0; index < order.size(); ++index)
        {
            order[index] = index;
        }
        for (std::size_t left = order.size(); left > 1; --left)
        {
            const auto chosen = static_cast<std::size_t>(system.Below(left));
            std::swap(order[left - 1U], order[chosen]);
        }
    }

    BenchReport
    RunBenchPlan(const BenchPlan &plan,
                 const BenchOptions &written,
                 BenchSystem *system,
                 BenchCalibrate calibrate)
    {
        if (plan.entries.empty())
        {
            Catch::throw_exception(std::invalid_argument(
                "the benchmark group " + plan.name + " has no candidate"));
        }
        SteadyBenchSystem machine;
        BenchSystem *const used = system != nullptr ? system : &machine;
        const BenchSettings &settings = used->Settings();
        const BenchOptions options = ResolveBenchOptions(written, settings);
        BenchReport report;
        report.name = plan.name;
        report.seed = options.seed;
        report.confidence = options.confidence;
        report.threshold = options.threshold;
        if (settings.skip)
        {
            return report;
        }

        // The threads of a cell are not pinned, so the audit of a run that has
        // some says so, and --bench-strict hears of it.
        if (!options.threads.empty())
        {
            report.environment = used->Audit(plan.build);
        }
        std::optional<ClockCalibration> calibration;
        {
            // The calibration and the audit see the thread as the cells do.
            // It holds the pin for as long as it lives.
            // cppcheck-suppress unreadVariable
            const std::shared_ptr<void> pin
                = settings.pinCpu ? used->Pin(*settings.pinCpu) : nullptr;
            if (options.threads.empty())
            {
                report.environment = used->Audit(plan.build);
            }
            calibration = used->Calibration();
            if (!calibration)
            {
                calibration = calibrate(used->Clock());
            }
        }
        if (!calibration)
        {
            Catch::throw_runtime_error("the benchmark clock does not advance");
        }
        // For the warm-up of the first cell.
        used->Seed(options.seed);

        report.calibration = *calibration;

        const std::size_t types = std::max<std::size_t>(plan.types.size(), 1);
        std::vector<std::vector<std::int64_t>> arguments = options.arguments;
        if (arguments.empty())
        {
            arguments.emplace_back();
        }
        std::vector<std::optional<std::size_t>> threads(options.threads.begin(),
                                                        options.threads.end());
        if (threads.empty())
        {
            threads.emplace_back();
        }

        for (std::size_t type = 0; type < types; ++type)
        {
            for (const auto &set : arguments)
            {
                // The cells that differ only in threads are scaled against
                // each other, and then judged.
                const std::size_t first = report.cells.size();
                for (const auto &count : threads)
                {
                    report.cells.push_back(
                        RunCell(plan,
                                options,
                                *used,
                                *calibration,
                                { type, &set, count, report.cells.size() }));
                }
                ScaleBenchCells(report.cells.data() + first,
                                report.cells.size() - first);
                for (std::size_t cell = first; cell < report.cells.size();
                     ++cell)
                {
                    JudgeBenchCell(report.cells[cell],
                                   options,
                                   plan.name,
                                   *used);
                }
            }
        }
        if (settings.strict)
        {
            JudgeBenchEnvironment(report, plan.line, *used);
        }
        used->Publish(report);
        return report;
    }
} // namespace Canonique::Catch3::Detail
