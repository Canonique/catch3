// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// Running benchmarks: Bench measures one piece of work, BenchGroup compares
/// several under the same conditions, and BENCHMARK_CASE is the test case they
/// usually live in.

#include <Canonique/Catch3/Benchmark/Builder.hpp>
#include <Canonique/Catch3/Benchmark/Meter.hpp>
#include <Canonique/Catch3/Benchmark/Report.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace Canonique::Catch3
{
    /// Stands for one type of types(); a body takes it to learn the type:
    ///
    ///     [](auto type) { using Value = typename decltype(type)::type; }
    template<typename Value>
    struct BenchType final
    {
        using type = Value;
    };

    template<typename... Types>
    class TypedBench;

    template<typename... Types>
    class TypedBenchGroup;

    namespace Detail
    {
        /// The body of a candidate for one type, without its own type.
        class BenchRunnable
        {
        public:
            BenchRunnable() = default;
            BenchRunnable(const BenchRunnable &) = delete;
            BenchRunnable(BenchRunnable &&) = delete;
            BenchRunnable &
            operator=(const BenchRunnable &) = delete;
            BenchRunnable &
            operator=(BenchRunnable &&) = delete;
            virtual ~BenchRunnable();

            /// Call the body for one epoch.
            virtual void
            Run(BenchMeter &meter) = 0;
        };

        /// A body takes the meter, or is itself the work.
        template<typename Body, typename... Extra>
        class BenchBody final: public BenchRunnable
        {
        public:
            explicit BenchBody(std::shared_ptr<Body> body)
                : body_(std::move(body))
            {}

            void
            Run(BenchMeter &meter) override
            {
                Invoke(meter, Extra{}...);
            }

        private:
            void
            Invoke(BenchMeter &meter, Extra... extra)
            {
                if constexpr (std::is_invocable_v<Body &,
                                                  BenchMeter &,
                                                  Extra &...>)
                {
                    (*body_)(meter, extra...);
                }
                else
                {
                    static_assert(
                        std::is_invocable_v<Body &, Extra &...>,
                        "a benchmark body takes (BenchMeter &) or is the work "
                        "itself; with types() it also takes the BenchType");
                    meter.measure([this, &extra...]() -> decltype(auto) {
                        return (*body_)(extra...);
                    });
                }
            }

            std::shared_ptr<Body> body_;
        };

        /// A candidate and its body for each type.
        struct BenchEntry final
        {
            std::string name;
            bool baseline = false;
            std::vector<std::unique_ptr<BenchRunnable>> bodies;
        };

        /// What is to run.
        struct BenchPlan final
        {
            std::string name;
            /// The names of types(), empty without it.
            std::vector<std::string> types;
            std::vector<BenchEntry> entries;
            /// Only a group compares with a baseline.
            bool group = false;
            /// How the file of the bodies was compiled.
            BuildFacts build;
            /// Where the benchmark was made; --bench-strict fails there.
            BenchLine line;
        };

        /// The name of a type, out of what BenchTypeSignature returned.
        [[nodiscard]] std::string
        BenchTypeName(const char *signature);

        template<typename Measured>
        [[nodiscard]] const char *
        BenchTypeSignature() noexcept
        {
#if defined(_MSC_VER) && !defined(__clang__)
            return __FUNCSIG__;
#else
            return __PRETTY_FUNCTION__;
#endif
        }

        using BenchCalibrate
            = std::optional<ClockCalibration> (*)(BenchmarkClock &);

        /// The calibration is compiled where a benchmark is run from, with the
        /// settings of its loops.
        template<typename Body>
        [[nodiscard]] std::optional<ClockCalibration>
        CalibrateForBench(BenchmarkClock &clock)
        {
            return CalibrateClock(clock);
        }

        /// Run the plan. A null system means the real machine.
        [[nodiscard]] BenchReport
        RunBenchPlan(const BenchPlan &plan,
                     const BenchOptions &written,
                     BenchSystem *system,
                     BenchCalibrate calibrate);

        /// Refuse a name that is taken and a second baseline.
        void
        CheckNewBenchEntry(const BenchPlan &plan,
                           const std::string &name,
                           bool baseline);

        /// Refuse types() after the candidates.
        void
        CheckBenchTypesFirst(const BenchPlan &plan);

        template<typename... Extra, typename Body>
        [[nodiscard]] std::unique_ptr<BenchRunnable>
        MakeBenchBody(const std::shared_ptr<Body> &body)
        {
            return std::make_unique<BenchBody<Body, Extra...>>(body);
        }

        /// A body for the time of one call: nothing is copied.
        template<typename Body>
        [[nodiscard]] auto
        BorrowBenchBody(Body &body)
        {
            if constexpr (std::is_function_v<Body>)
            {
                return std::make_shared<Body *>(&body);
            }
            else
            {
                return std::shared_ptr<Body>(std::shared_ptr<void>(),
                                             std::addressof(body));
            }
        }
    } // namespace Detail

    /// One benchmark.
    class Bench final: public Detail::BenchBuilder<Bench>
    {
    public:
        explicit Bench(std::string name, BenchLine line = BenchLine::Here())
            : name_(std::move(name))
            , line_(line)
        {}

        /// Take the clock, the order and the counters from `system`, which has
        /// to outlive the run. For tests.
        Bench(std::string name,
              Detail::BenchSystem &system,
              BenchLine line = BenchLine::Here())
            : Detail::BenchBuilder<Bench>(&system)
            , name_(std::move(name))
            , line_(line)
        {}

        /// Measure for each of these types. The body then takes a BenchType.
        template<typename... Types>
        [[nodiscard]] TypedBench<Types...>
        types()
        {
            return TypedBench<Types...>(name_, options_, system_, line_);
        }

        /// Measure `body`, which is `void(BenchMeter &)` or the work itself. A
        /// budget that is not kept fails the running test case. What the body
        /// throws leaves run(). With --skip-benchmarks nothing is measured and
        /// the report has no cells.
        template<typename Body>
        BenchReport
        run(Body &&body)
        {
            const auto borrowed = Detail::BorrowBenchBody(body);
            Detail::BenchPlan plan;
            plan.name = name_;
            Detail::BenchEntry entry;
            entry.name = name_;
            entry.bodies.push_back(Detail::MakeBenchBody<>(borrowed));
            plan.entries.push_back(std::move(entry));
            plan.build = CurrentBuildFacts();
            plan.line = line_;
            return Detail::RunBenchPlan(
                plan,
                options_,
                system_,
                &Detail::CalibrateForBench<std::remove_reference_t<Body>>);
        }

    private:
        std::string name_;
        BenchLine line_;
    };

    /// One benchmark over several types. Made by Bench::types().
    template<typename... Types>
    class TypedBench final: public Detail::BenchBuilder<TypedBench<Types...>>
    {
        static_assert(sizeof...(Types) > 0, "types<>() needs a type");

    public:
        TypedBench(std::string name,
                   Detail::BenchOptions options,
                   Detail::BenchSystem *system,
                   BenchLine line)
            : Detail::BenchBuilder<TypedBench<Types...>>(std::move(options),
                                                         system)
            , name_(std::move(name))
            , line_(line)
        {}

        /// Measure `body` for every type.
        template<typename Body>
        BenchReport
        run(Body &&body)
        {
            const auto borrowed = Detail::BorrowBenchBody(body);
            Detail::BenchPlan plan;
            plan.name = name_;
            plan.types = { Detail::BenchTypeName(
                Detail::BenchTypeSignature<Types>())... };
            Detail::BenchEntry entry;
            entry.name = name_;
            (entry.bodies.push_back(
                 Detail::MakeBenchBody<BenchType<Types>>(borrowed)),
             ...);
            plan.entries.push_back(std::move(entry));
            plan.build = CurrentBuildFacts();
            plan.line = line_;
            return Detail::RunBenchPlan(
                plan,
                this->options_,
                this->system_,
                &Detail::CalibrateForBench<std::remove_reference_t<Body>>);
        }

    private:
        std::string name_;
        BenchLine line_;
    };

    /// Candidates measured under the same conditions, their epochs interleaved
    /// in a random order, and compared with the baseline.
    class BenchGroup final: public Detail::BenchBuilder<BenchGroup>
    {
    public:
        explicit BenchGroup(std::string name,
                            BenchLine line = BenchLine::Here())
        {
            plan_.name = std::move(name);
            plan_.group = true;
            plan_.line = line;
        }

        /// As Bench(name, system). For tests.
        BenchGroup(std::string name,
                   Detail::BenchSystem &system,
                   BenchLine line = BenchLine::Here())
            : Detail::BenchBuilder<BenchGroup>(&system)
        {
            plan_.name = std::move(name);
            plan_.group = true;
            plan_.line = line;
        }

        /// Measure for each of these types. Call it before the candidates,
        /// whose bodies then take a BenchType.
        template<typename... Types>
        [[nodiscard]] TypedBenchGroup<Types...>
        types()
        {
            Detail::CheckBenchTypesFirst(plan_);
            return TypedBenchGroup<Types...>(plan_.name,
                                             options_,
                                             system_,
                                             plan_.line);
        }

        /// Add what the others are compared with. A group has at most one.
        template<typename Body>
        BenchGroup &
        baseline(std::string name, Body &&body)
        {
            return Add(std::move(name), std::forward<Body>(body), true);
        }

        /// Add a candidate. Names are unique in a group.
        template<typename Body>
        BenchGroup &
        candidate(std::string name, Body &&body)
        {
            return Add(std::move(name), std::forward<Body>(body), false);
        }

        /// Measure every candidate, as Bench::run does one.
        BenchReport
        run()
        {
            return Detail::RunBenchPlan(plan_, options_, system_, calibrate_);
        }

    private:
        template<typename Body>
        BenchGroup &
        Add(std::string name, Body &&body, bool isBaseline)
        {
            using Stored = std::decay_t<Body>;
            Detail::CheckNewBenchEntry(plan_, name, isBaseline);
            Detail::BenchEntry entry;
            entry.name = std::move(name);
            entry.baseline = isBaseline;
            entry.bodies.push_back(Detail::MakeBenchBody<>(
                std::make_shared<Stored>(std::forward<Body>(body))));
            plan_.entries.push_back(std::move(entry));
            plan_.build = CurrentBuildFacts();
            calibrate_ = &Detail::CalibrateForBench<Stored>;
            return *this;
        }

        Detail::BenchPlan plan_;
        Detail::BenchCalibrate calibrate_ = nullptr;
    };

    /// A group over several types. Made by BenchGroup::types().
    template<typename... Types>
    class TypedBenchGroup final
        : public Detail::BenchBuilder<TypedBenchGroup<Types...>>
    {
        static_assert(sizeof...(Types) > 0, "types<>() needs a type");

    public:
        TypedBenchGroup(std::string name,
                        Detail::BenchOptions options,
                        Detail::BenchSystem *system,
                        BenchLine line)
            : Detail::BenchBuilder<TypedBenchGroup<Types...>>(
                  std::move(options),
                  system)
        {
            plan_.name = std::move(name);
            plan_.group = true;
            plan_.line = line;
            plan_.types = { Detail::BenchTypeName(
                Detail::BenchTypeSignature<Types>())... };
        }

        /// As BenchGroup::baseline.
        template<typename Body>
        TypedBenchGroup &
        baseline(std::string name, Body &&body)
        {
            return Add(std::move(name), std::forward<Body>(body), true);
        }

        /// As BenchGroup::candidate.
        template<typename Body>
        TypedBenchGroup &
        candidate(std::string name, Body &&body)
        {
            return Add(std::move(name), std::forward<Body>(body), false);
        }

        /// Measure every candidate for every type.
        BenchReport
        run()
        {
            return Detail::RunBenchPlan(plan_,
                                        this->options_,
                                        this->system_,
                                        calibrate_);
        }

    private:
        template<typename Body>
        TypedBenchGroup &
        Add(std::string name, Body &&body, bool isBaseline)
        {
            using Stored = std::decay_t<Body>;
            Detail::CheckNewBenchEntry(plan_, name, isBaseline);
            const auto shared
                = std::make_shared<Stored>(std::forward<Body>(body));
            Detail::BenchEntry entry;
            entry.name = std::move(name);
            entry.baseline = isBaseline;
            (entry.bodies.push_back(
                 Detail::MakeBenchBody<BenchType<Types>>(shared)),
             ...);
            plan_.entries.push_back(std::move(entry));
            plan_.build = CurrentBuildFacts();
            calibrate_ = &Detail::CalibrateForBench<Stored>;
            return *this;
        }

        Detail::BenchPlan plan_;
        Detail::BenchCalibrate calibrate_ = nullptr;
    };
} // namespace Canonique::Catch3

// A test case of benchmarks. It is used as TEST_CASE is, and has the tag
// [!benchmark], so a run of all tests leaves it out; select it by name or tag:
//
//     BENCHMARK_CASE("Sorting", "[sort]") { ... }
#define CATCH3_INTERNAL_BENCHMARK_EXPAND(value) value
#if !defined(CATCH_CONFIG_DISABLE)
#    define CATCH3_INTERNAL_BENCHMARK_CASE(name, tags, ...)                    \
        INTERNAL_CATCH_TESTCASE(name, "[!benchmark]" tags)
#else
#    define CATCH3_INTERNAL_BENCHMARK_CASE(name, tags, ...)                    \
        INTERNAL_CATCH_TESTCASE_NO_REGISTRATION(                               \
            INTERNAL_CATCH_UNIQUE_NAME(CATCH2_INTERNAL_TEST_),                 \
            name)
#endif
#if defined(CATCH_CONFIG_PREFIX_ALL)
#    define CATCH_BENCHMARK_CASE(...)                                          \
        CATCH3_INTERNAL_BENCHMARK_EXPAND(                                      \
            CATCH3_INTERNAL_BENCHMARK_CASE(__VA_ARGS__, "", ))
#else
#    define BENCHMARK_CASE(...)                                                \
        CATCH3_INTERNAL_BENCHMARK_EXPAND(                                      \
            CATCH3_INTERNAL_BENCHMARK_CASE(__VA_ARGS__, "", ))
#endif
