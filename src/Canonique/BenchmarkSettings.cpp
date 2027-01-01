// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// What the command line and catch3.json give the benchmarks of a process, and
// where the reports of its runs go. Tests replace all of it through
// BenchSystem, so that theirs depend on neither.

#include <Canonique/Catch3/Benchmark/Affinity.hpp>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "BenchmarkEngine.hpp"

namespace Canonique::Catch3::Detail
{
    namespace
    {
        /// Set before tests run and only read while they do.
        BenchSettings &
        ProcessSettings() noexcept
        {
            static BenchSettings settings;
            return settings;
        }

        struct Observer final
        {
            /// Benchmarks may run on threads of a test's own.
            std::mutex mutex;
            BenchObserver call;
        };

        Observer &
        ProcessObserver()
        {
            // Never destroyed: a benchmark may run while the program exits.
            static auto *observer = new Observer();
            return *observer;
        }

        /// Where a value comes from; the higher one wins.
        enum class Source : std::uint8_t
        {
            kDefault,
            kProject,
            kCode,
            kCommandLine,
        };

        [[nodiscard]] Source
        SourceOf(bool typed, bool code, bool project) noexcept
        {
            if (typed)
            {
                return Source::kCommandLine;
            }
            if (code)
            {
                return Source::kCode;
            }
            return project ? Source::kProject : Source::kDefault;
        }

        /// Put what `values` says in place of what `options` has.
        void
        Overlay(BenchOptions &options, const BenchValues &values) noexcept
        {
            options.precision = values.precision.value_or(options.precision);
            options.minimumTime
                = values.minimumTime.value_or(options.minimumTime);
            options.maximumTime
                = values.maximumTime.value_or(options.maximumTime);
            options.warmup = values.warmup.value_or(options.warmup);
            options.confidence = values.confidence.value_or(options.confidence);
            options.threshold = values.threshold.value_or(options.threshold);
            if (values.counters)
            {
                options.counters = *values.counters != BenchCounterMode::kNone;
            }
            options.trackAllocations
                = values.trackAllocations.value_or(options.trackAllocations);
        }
    } // namespace

    void
    UseBenchSettings(const BenchSettings &settings) noexcept
    {
        ProcessSettings() = settings;
    }

    void
    SetBenchObserver(BenchObserver observer)
    {
        Observer &target = ProcessObserver();
        const std::scoped_lock lock(target.mutex);
        target.call = std::move(observer);
    }

    BenchOptions
    ConfiguredBenchOptions(const BenchSystem *system)
    {
        const BenchSettings &settings
            = system != nullptr ? system->Settings() : ProcessSettings();
        BenchOptions options;
        Overlay(options, settings.project);
        return options;
    }

    BenchOptions
    ResolveBenchOptions(BenchOptions options, const BenchSettings &settings)
    {
        const BenchValues &typed = settings.commandLine;
        const Source minimum
            = SourceOf(typed.minimumTime.has_value(),
                       options.minimumTimeSet,
                       settings.project.minimumTime.has_value());
        const Source maximum
            = SourceOf(typed.maximumTime.has_value(),
                       options.maximumTimeSet,
                       settings.project.maximumTime.has_value());
        Overlay(options, typed);
        // Crossed times of one source are left as they are: the longest ends
        // the run, and of the options the runner refuses such a pair.
        if (options.minimumTime > options.maximumTime)
        {
            if (minimum > maximum)
            {
                options.maximumTime = options.minimumTime;
            }
            else if (maximum > minimum)
            {
                options.minimumTime = options.maximumTime;
            }
        }
        return options;
    }

    const BenchSettings &
    BenchSystem::Settings() const noexcept
    {
        static const BenchSettings defaults;
        return defaults;
    }

    std::shared_ptr<void>
    BenchSystem::Pin(int /*cpu*/)
    {
        return nullptr;
    }

    std::vector<EnvironmentFinding>
    BenchSystem::Audit(const BuildFacts & /*build*/)
    {
        return {};
    }

    void
    BenchSystem::Publish(const BenchReport & /*report*/)
    {}

    const BenchSettings &
    SteadyBenchSystem::Settings() const noexcept
    {
        return ProcessSettings();
    }

    std::shared_ptr<void>
    SteadyBenchSystem::Pin(int cpu)
    {
        // A pin that cannot be had shows in the audit as not pinned.
        return std::make_shared<CpuPin>(cpu);
    }

    std::vector<EnvironmentFinding>
    SteadyBenchSystem::Audit(const BuildFacts &build)
    {
        return AuditEnvironment(build);
    }

    void
    SteadyBenchSystem::Publish(const BenchReport &report)
    {
        Observer &observer = ProcessObserver();
        const std::scoped_lock lock(observer.mutex);
        if (observer.call)
        {
            observer.call(report);
        }
    }
} // namespace Canonique::Catch3::Detail
