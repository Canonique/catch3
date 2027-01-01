// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// What the builders of Bench and BenchGroup accept. A value that would make a
// run meaningless or endless is refused where it is given.

#include <Canonique/Catch3/Benchmark/Bench.hpp>
#include <Progmasoft/Catch3/Internal/Enforce.hpp>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace Canonique::Catch3::Detail
{
    namespace
    {
        /// The most sets of parameters of one benchmark.
        constexpr std::size_t kMaximumArgumentSets = 10000;
        constexpr std::size_t kMaximumThreads = 1024;

        void
        Require(bool condition, const char *message)
        {
            if (!condition)
            {
                Catch::throw_exception(std::invalid_argument(message));
            }
        }

        void
        RequireRoom(const BenchOptions &options, std::uint64_t added)
        {
            Require(added <= kMaximumArgumentSets - options.arguments.size(),
                    "a benchmark takes at most 10000 sets of parameters");
        }

        void
        AppendValues(BenchOptions &options,
                     const std::vector<std::int64_t> &values)
        {
            RequireRoom(options, values.size());
            for (const std::int64_t value : values)
            {
                options.arguments.push_back({ value });
            }
        }
    } // namespace

    void
    SetEpochs(BenchOptions &options, std::size_t count)
    {
        Require(count > 0, "epochs() needs at least 1");
        options.epochs = count;
    }

    void
    SetIterations(BenchOptions &options, std::uint64_t count)
    {
        Require(count > 0, "iterations() needs at least 1");
        options.iterations = count;
    }

    void
    SetEpochTime(BenchOptions &options, std::chrono::nanoseconds time)
    {
        Require(time.count() > 0, "epochTime() needs a positive time");
        options.epochTime = time;
    }

    void
    SetWarmup(BenchOptions &options, std::chrono::nanoseconds time)
    {
        Require(time.count() >= 0, "warmup() needs a time of 0 or more");
        options.warmup = time;
    }

    void
    SetMinimumTime(BenchOptions &options, std::chrono::nanoseconds time)
    {
        Require(time.count() >= 0, "minTime() needs a time of 0 or more");
        options.minimumTime = time;
        options.minimumTimeSet = true;
    }

    void
    SetMaximumTime(BenchOptions &options, std::chrono::nanoseconds time)
    {
        Require(time.count() > 0, "maxTime() needs a positive time");
        options.maximumTime = time;
        options.maximumTimeSet = true;
    }

    void
    SetPrecision(BenchOptions &options, double fraction)
    {
        Require(std::isfinite(fraction) && fraction >= 0.0,
                "precision() needs a fraction of 0 or more");
        options.precision = fraction;
    }

    void
    SetConfidence(BenchOptions &options, double level)
    {
        Require(level > 0.0 && level < 1.0,
                "confidence() needs a level between 0 and 1");
        options.confidence = level;
    }

    void
    SetThreshold(BenchOptions &options, double fraction)
    {
        Require(std::isfinite(fraction) && fraction >= 0.0,
                "threshold() needs a fraction of 0 or more");
        options.threshold = fraction;
    }

    void
    SetMaximumBatch(BenchOptions &options, std::uint64_t count)
    {
        Require(count > 0, "maximumBatch() needs at least 1");
        options.maximumBatch = count;
    }

    void
    AddRange(BenchOptions &options,
             std::int64_t lowest,
             std::int64_t highest,
             std::int64_t multiplier)
    {
        Require(lowest >= 0 && highest >= lowest,
                "range() needs 0 <= lowest <= highest");
        Require(multiplier >= 2, "range() needs a multiplier of 2 or more");
        std::vector<std::int64_t> values{ lowest };
        std::int64_t value = lowest;
        // 0 has no powers to grow by, so the next value is 1.
        if (value == 0 && highest > 0)
        {
            value = 1;
            if (value < highest)
            {
                values.push_back(value);
            }
        }
        // Compared by division, so that the product cannot overflow.
        while (value > 0 && value <= highest / multiplier)
        {
            value *= multiplier;
            if (value < highest)
            {
                values.push_back(value);
            }
        }
        if (highest != lowest)
        {
            values.push_back(highest);
        }
        AppendValues(options, values);
    }

    void
    AddDenseRange(BenchOptions &options,
                  std::int64_t lowest,
                  std::int64_t highest,
                  std::int64_t step)
    {
        Require(highest >= lowest, "denseRange() needs lowest <= highest");
        Require(step > 0, "denseRange() needs a positive step");
        // Unsigned arithmetic holds every distance between two of its ends.
        const auto distance = static_cast<std::uint64_t>(highest)
                              - static_cast<std::uint64_t>(lowest);
        const std::uint64_t steps = distance / static_cast<std::uint64_t>(step);
        Require(steps < kMaximumArgumentSets,
                "a benchmark takes at most 10000 sets of parameters");
        std::vector<std::int64_t> values;
        values.reserve(static_cast<std::size_t>(steps) + 1U);
        std::int64_t value = lowest;
        values.push_back(value);
        for (std::uint64_t taken = 0; taken < steps; ++taken)
        {
            value += step;
            values.push_back(value);
        }
        AppendValues(options, values);
    }

    void
    AddArguments(BenchOptions &options,
                 const std::vector<std::int64_t> &arguments)
    {
        Require(!arguments.empty(), "args() needs at least one parameter");
        RequireRoom(options, 1);
        options.arguments.push_back(arguments);
    }

    void
    AddCartesian(BenchOptions &options,
                 const std::vector<std::vector<std::int64_t>> &axes)
    {
        Require(!axes.empty(), "cartesian() needs at least one axis");
        std::uint64_t combinations = 1;
        for (const auto &axis : axes)
        {
            Require(!axis.empty(), "an axis of cartesian() has no value");
            Require(axis.size() <= kMaximumArgumentSets / combinations,
                    "a benchmark takes at most 10000 sets of parameters");
            combinations *= axis.size();
        }
        RequireRoom(options, combinations);
        for (std::uint64_t index = 0; index < combinations; ++index)
        {
            // The first axis changes slowest.
            std::vector<std::int64_t> arguments(axes.size());
            std::uint64_t left = index;
            for (std::size_t axis = axes.size(); axis-- > 0;)
            {
                const std::uint64_t size = axes[axis].size();
                arguments[axis]
                    = axes[axis][static_cast<std::size_t>(left % size)];
                left /= size;
            }
            options.arguments.push_back(std::move(arguments));
        }
    }

    void
    AddThreads(BenchOptions &options, const std::vector<std::size_t> &counts)
    {
        Require(!counts.empty(), "threads() needs at least one number");
        for (const std::size_t count : counts)
        {
            Require(count > 0 && count <= kMaximumThreads,
                    "threads() needs numbers from 1 to 1024");
        }
        options.threads.insert(options.threads.end(),
                               counts.begin(),
                               counts.end());
    }

    void
    AddBudget(BenchOptions &options, const BenchBudget &budget)
    {
        if (budget.kind == BenchBudgetKind::kMaximumLatency)
        {
            Require(std::isfinite(budget.limit) && budget.limit >= 0.0,
                    "expectMaxLatency() needs a time of 0 or more");
        }
        if (budget.kind == BenchBudgetKind::kMinimumThroughput)
        {
            Require(std::isfinite(budget.limit) && budget.limit > 0.0,
                    "expectMinThroughput() needs a positive number");
        }
        options.budgets.push_back(budget);
    }

    void
    CheckNewBenchEntry(const BenchPlan &plan,
                       const std::string &name,
                       bool baseline)
    {
        for (const auto &entry : plan.entries)
        {
            if (entry.name == name)
            {
                Catch::throw_exception(std::invalid_argument(
                    "the group " + plan.name + " has two candidates named "
                    + name));
            }
            Require(!(baseline && entry.baseline),
                    "a benchmark group has at most one baseline");
        }
    }

    void
    CheckBenchTypesFirst(const BenchPlan &plan)
    {
        Require(plan.entries.empty(),
                "call types() before the baseline and the candidates");
    }

    std::string
    BenchTypeName(const char *signature)
    {
        // GCC and Clang write "[Measured = int]", MSVC writes
        // "BenchTypeSignature<int>(void)".
        const std::string_view text(signature);
        constexpr std::string_view kAssigned = "Measured = ";
        constexpr std::string_view kOpen = "BenchTypeSignature<";
        std::size_t begin = text.find(kAssigned);
        std::size_t end = std::string_view::npos;
        if (begin != std::string_view::npos)
        {
            begin += kAssigned.size();
            end = text.find(';', begin);
            if (end == std::string_view::npos)
            {
                end = text.rfind(']');
            }
        }
        else if (begin = text.find(kOpen); begin != std::string_view::npos)
        {
            begin += kOpen.size();
            end = text.rfind(">(void)");
        }
        if (begin == std::string_view::npos || end == std::string_view::npos
            || end < begin)
        {
            return std::string(text);
        }
        return std::string(text.substr(begin, end - begin));
    }
} // namespace Canonique::Catch3::Detail
