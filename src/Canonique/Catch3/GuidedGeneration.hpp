// Copyright (c) 2026-2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/ForAll.hpp>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

namespace Canonique::Catch3
{
    /// Source that caused a generated regression example to be retained.
    enum class ExampleOrigin : std::uint8_t
    {
        /// Loaded from the example database of an earlier run.
        kHistorySeed,
        /// Reached one or more previously unseen coverage points.
        kCoverage,
        /// Distinguished a surviving mutant from the original implementation.
        kMutation,
        /// Triggered a property assertion failure or exception.
        kFailure,
    };

    /// One minimized regression example produced by guided test generation.
    struct GeneratedExample final
    {
        std::string id;
        ExampleOrigin origin = ExampleOrigin::kCoverage;
        std::string reason;
        /// Catch3 property replay token (`c3.SIZE.HEX...`), directly
        /// replayable via `PropertyOptions::Replay` without the generator.
        std::string replayToken;
        /// Human-readable rendering of the generated argument(s).
        std::string inputDescription;
        /// Non-empty when `origin == ExampleOrigin::kMutation`.
        std::string mutantId;
        /// Novel coverage point identifiers reached by this example.
        std::vector<std::uint64_t> newCoveragePoints;
        /// Number of shrink checks spent minimizing this choice sequence.
        std::size_t shrinkSteps = 0;
    };

    /// Configuration for coverage-, mutation-, and history-guided generation.
    struct GuidedGenerationOptions final
    {
        /// Stable identifier used to key the example database and name emitted
        /// `TEST_CASE` entries.
        std::string name;
        /// Directory for incremental corpus and failure-example storage. Empty
        /// falls back to `CATCH3_PROPERTY_DATABASE` (or disables persistence
        /// when that variable is unset).
        std::string databasePath;
        /// Deterministic root seed for exploration and choice mutation.
        std::uint64_t seed = 0xC47C46E9ULL;
        /// Maximum number of new exploration/mutation trials to execute.
        std::size_t maxIterations = 250;
        /// Maximum number of choice sequences retained in the active corpus.
        std::size_t maxCorpusSize = 128;
        /// Shrink check budget per newly discovered example.
        std::size_t maxShrinkSteps = 200;
        /// Maximum discarded trials per iteration before stopping early.
        std::size_t maxDiscardRatio = 10;
        /// When true, shrinks newly discovered coverage/mutation examples while
        /// preserving their distinguishing signal.
        bool shrinkGenerated = true;
        /// When true, persists newly discovered replay tokens to the example
        /// database so subsequent runs continue incrementally.
        bool persistToDatabase = true;
        /// Optional path where standalone C++ `TEST_CASE` definitions are
        /// written atomically. Requires a non-empty `replayExpression`.
        std::filesystem::path outputTestFile;
        /// Catch3 tag attached to emitted `TEST_CASE` definitions.
        std::string testTag = "[generated]";
        /// Optional header path emitted as `#include <...>` in generated test
        /// files.
        std::string helperInclude;
        /// C++ snippet template for emitted `TEST_CASE` bodies where `{TOKEN}`
        /// is replaced by the quoted replay token literal. Required when
        /// writing executable test files via `outputTestFile` or
        /// `WriteGeneratedTestFile`.
        std::string replayExpression;
        /// Optional external coverage collector invoked after each trial
        /// (merged with `CATCH3_COVERAGE_POINT`/`CATCH3_COVERAGE_BRANCH` hits).
        std::function<std::vector<std::uint64_t>()> externalCoverageCollector;
    };

    /// Aggregate summary and examples from a guided test generation run.
    struct GuidedGenerationReport final
    {
        std::string name;
        std::vector<GeneratedExample> examples;
        std::vector<std::string> errors;
        std::size_t iterationsRun = 0;
        std::size_t discarded = 0;
        std::size_t historySeedsLoaded = 0;
        std::size_t uniqueCoveragePoints = 0;
        std::size_t mutantsTested = 0;
        std::size_t mutantsDistinguished = 0;
        std::size_t tokensPersisted = 0;

        [[nodiscard]] bool
        Succeeded() const noexcept
        {
            return errors.empty();
        }
    };

    /// One surviving mutant candidate evaluated against an original function
    /// during mutation-guided test generation.
    template<typename Function>
    struct MutantVariant final
    {
        std::string id;
        std::string description;
        Function fn;
    };

    /// Computes a stable 64-bit coverage point identifier from source location
    /// and an optional discriminator tag.
    [[nodiscard]] std::uint64_t
    MakeCoveragePointId(std::string_view file,
                        std::size_t line,
                        std::uint64_t tag = 0) noexcept;

    /// Records a coverage point hit in the active thread-local trace scope, if
    /// any. Cheap no-op outside guided generation.
    void
    RecordCoveragePoint(std::uint64_t pointId) noexcept;

    /// Records a branch outcome (`taken` true/false) at `file:line` and returns
    /// `taken` unchanged so it can wrap branch conditions inline.
    bool
    RecordCoverageBranch(std::string_view file,
                         std::size_t line,
                         bool taken) noexcept;

    /// Thread-local RAII scope collecting coverage point hits recorded during a
    /// single trial. Safely supports nesting.
    class CoverageTraceScope final
    {
    public:
        CoverageTraceScope();
        CoverageTraceScope(const CoverageTraceScope &) = delete;
        CoverageTraceScope &
        operator=(const CoverageTraceScope &) = delete;
        ~CoverageTraceScope();

        /// Returns the sorted, deduplicated coverage points hit inside this
        /// scope and clears the internal buffer.
        [[nodiscard]] std::vector<std::uint64_t>
        TakePoints();

    private:
        std::vector<std::uint64_t> points_;
        std::vector<std::uint64_t> *previous_ = nullptr;
    };

    [[nodiscard]] std::string_view
    ExampleOriginName(ExampleOrigin origin) noexcept;

    /// Loads stored replay tokens for `name` from `databaseDir` (reading both
    /// the guided corpus file and any failing examples stored by `ForAll`).
    [[nodiscard]] std::vector<std::string>
    LoadGuidedCorpusTokens(const std::filesystem::path &databaseDir,
                           std::string_view name);

    /// Atomically appends deduplicated replay tokens to the guided corpus file
    /// for `name` under `databaseDir`.
    [[nodiscard]] bool
    SaveGuidedCorpusTokens(const std::filesystem::path &databaseDir,
                           std::string_view name,
                           const std::vector<std::string> &tokens,
                           std::string &errorOut);

    /// Renders standalone C++ Catch3 `TEST_CASE` definitions for every
    /// generated example in `report` so they run without the generator.
    [[nodiscard]] std::string
    RenderGeneratedTestFile(const GuidedGenerationReport &report,
                            const GuidedGenerationOptions &options);

    /// Atomically writes `RenderGeneratedTestFile(report, options)` to `path`,
    /// refusing symbolic links.
    [[nodiscard]] bool
    WriteGeneratedTestFile(const std::filesystem::path &path,
                           const GuidedGenerationReport &report,
                           const GuidedGenerationOptions &options,
                           std::string &errorOut);

    /// Formats a human-readable summary of generated examples and statistics.
    [[nodiscard]] std::string
    FormatGuidedGenerationSummary(const GuidedGenerationReport &report);

    /// Serializes `report` as version 1 `"format": "catch3-guided-generation"`
    /// JSON.
    [[nodiscard]] std::string
    FormatGuidedGenerationJson(const GuidedGenerationReport &report);

    namespace Detail
    {
        struct GuidedTrialOutcome final
        {
            Progmasoft::Catch3::Detail::TrialVerdict verdict
                = Progmasoft::Catch3::Detail::TrialVerdict::kPassed;
            std::string reason;
            std::string description;
            std::vector<std::uint64_t> coveragePoints;
        };

        using GuidedTrialRunner = std::function<GuidedTrialOutcome(
            Progmasoft::Catch3::ChoiceSource &,
            bool describe)>;

        struct GuidedMutantProbeResult final
        {
            bool valid = false;
            bool errored = false;
            bool distinguished = false;
            std::string error;
            std::string detail;
            std::string description;
            std::vector<std::uint64_t> coveragePoints;
        };

        struct GuidedMutantProbe final
        {
            std::string id;
            std::string description;
            std::function<GuidedMutantProbeResult(
                Progmasoft::Catch3::ChoiceSource &,
                bool describe)>
                evaluate;
        };

        [[nodiscard]] GuidedGenerationReport
        RunCoverageGuidedEngine(const GuidedGenerationOptions &options,
                                const GuidedTrialRunner &runner);

        [[nodiscard]] GuidedGenerationReport
        RunMutationGuidedEngine(const GuidedGenerationOptions &options,
                                const std::vector<GuidedMutantProbe> &probes);

        template<typename Body, typename... ValueTypes>
        [[nodiscard]] GuidedGenerationReport
        GenerateCoverageGuidedWith(
            const GuidedGenerationOptions &options,
            Body body,
            Progmasoft::Catch3::Strategy<ValueTypes>... strategies)
        {
            static_assert(sizeof...(ValueTypes) > 0,
                          "GenerateCoverageGuided needs at least one strategy");
            const auto input
                = Progmasoft::Catch3::Gen::Tuples(std::move(strategies)...);
            const GuidedTrialRunner runner
                = [&](Progmasoft::Catch3::ChoiceSource &source,
                      bool describe) -> GuidedTrialOutcome {
                GuidedTrialOutcome guided;
                Progmasoft::Catch3::Detail::TrialOutcome trial;
                auto values = Progmasoft::Catch3::Detail::DrawGuarded(input,
                                                                      source,
                                                                      trial);
                if (!values.has_value())
                {
                    guided.verdict = trial.Verdict;
                    guided.reason = std::move(trial.Reason);
                    return guided;
                }
                if (describe)
                {
                    guided.description
                        = Progmasoft::Catch3::Detail::DescribeArguments(
                            *values);
                }
                CoverageTraceScope trace;
                Progmasoft::Catch3::Detail::RunBody(body,
                                                    std::as_const(*values),
                                                    trial);
                guided.coveragePoints = trace.TakePoints();
                guided.verdict = trial.Verdict;
                guided.reason = std::move(trial.Reason);
                return guided;
            };
            return RunCoverageGuidedEngine(options, runner);
        }

        template<typename ArgumentsTuple, std::size_t... StrategyIndex>
        [[nodiscard]] GuidedGenerationReport
        GenerateCoverageGuidedUnpack(const GuidedGenerationOptions &options,
                                     ArgumentsTuple &packedArguments,
                                     std::index_sequence<StrategyIndex...>)
        {
            constexpr std::size_t kBodyIndex
                = std::tuple_size_v<ArgumentsTuple> - 1U;
            static_assert(sizeof...(StrategyIndex) == kBodyIndex,
                          "strategy index pack must exclude trailing body");
            return GenerateCoverageGuidedWith(
                options,
                std::get<kBodyIndex>(packedArguments),
                std::get<StrategyIndex>(packedArguments)...);
        }

        template<typename Fn, typename Tuple>
        [[nodiscard]] auto
        InvokeForComparison(Fn &&fn,
                            const Tuple &values,
                            bool &threwOut,
                            std::string &exceptionTypeOut,
                            std::string &exceptionMessageOut)
        {
            using ResultType = Progmasoft::Catch3::Detail::RemoveCvRef<
                decltype(std::apply(fn, values))>;
            threwOut = false;
            exceptionTypeOut.clear();
            exceptionMessageOut.clear();
#if defined(__cpp_exceptions)
            try
            {
#endif
                return std::optional<ResultType>{ std::apply(fn, values) };
#if defined(__cpp_exceptions)
            }
            catch (const std::exception &ex)
            {
                threwOut = true;
#    if defined(__cpp_rtti) || defined(__GXX_RTTI) || defined(_CPPRTTI)
                exceptionTypeOut = typeid(ex).name();
#    else
                exceptionTypeOut = "std::exception";
#    endif
                exceptionMessageOut = ex.what();
            }
            catch (...)
            {
                threwOut = true;
                exceptionTypeOut = "<non-standard>";
                exceptionMessageOut = "non-standard exception";
            }
            return std::optional<ResultType>{};
#endif
        }
    } // namespace Detail

    /// Runs coverage- and history-guided test generation over one or more
    /// Catch3 strategies:
    ///
    ///     GenerateCoverageGuided(options, strategy..., body)
    ///
    /// Seeds exploration from stored replay tokens in `options.databasePath`
    /// (or `CATCH3_PROPERTY_DATABASE`), mutates choice sequences that reach new
    /// coverage points, minimizes newly discovered examples, persists replay
    /// tokens, and optionally writes standalone C++ `TEST_CASE` definitions.
    template<typename... Arguments>
    [[nodiscard]] GuidedGenerationReport
    GenerateCoverageGuided(const GuidedGenerationOptions &options,
                           Arguments &&...arguments)
    {
        constexpr std::size_t kArgumentCount = sizeof...(Arguments);
        static_assert(kArgumentCount >= 2,
                      "GenerateCoverageGuided needs strategies and a body");
        constexpr std::size_t kStrategyCount = kArgumentCount - 1U;
        auto packedArguments
            = std::forward_as_tuple(std::forward<Arguments>(arguments)...);
        return Detail::GenerateCoverageGuidedUnpack(
            options,
            packedArguments,
            std::make_index_sequence<kStrategyCount>{});
    }

    /// Searches for minimal inputs that distinguish surviving mutants from
    /// `originalFn`, seeded from the example database and guided by coverage
    /// feedback:
    ///
    ///     GenerateMutationGuided(options, originalFn, mutants, strategy...)
    template<typename OriginalFn, typename MutantFn, typename... ValueTypes>
    [[nodiscard]] GuidedGenerationReport
    GenerateMutationGuided(
        const GuidedGenerationOptions &options,
        OriginalFn originalFn,
        const std::vector<MutantVariant<MutantFn>> &mutants,
        Progmasoft::Catch3::Strategy<ValueTypes>... strategies)
    {
        static_assert(sizeof...(ValueTypes) > 0,
                      "GenerateMutationGuided needs at least one strategy");
        const auto input
            = Progmasoft::Catch3::Gen::Tuples(std::move(strategies)...);

        std::vector<Detail::GuidedMutantProbe> probes;
        probes.reserve(mutants.size());
        for (const auto &mutant : mutants)
        {
            Detail::GuidedMutantProbe probe;
            probe.id = mutant.id;
            probe.description = mutant.description;
            probe.evaluate =
                [input, originalFn, mutantFn = mutant.fn](
                    Progmasoft::Catch3::ChoiceSource &source,
                    bool describe) mutable -> Detail::GuidedMutantProbeResult {
                Detail::GuidedMutantProbeResult result;
                Progmasoft::Catch3::Detail::TrialOutcome drawOutcome;
                auto values
                    = Progmasoft::Catch3::Detail::DrawGuarded(input,
                                                              source,
                                                              drawOutcome);
                if (!values.has_value())
                {
                    if (drawOutcome.Verdict
                        == Progmasoft::Catch3::Detail::TrialVerdict::kErrored)
                    {
                        result.errored = true;
                        result.error = std::move(drawOutcome.Reason);
                    }
                    return result;
                }
                result.valid = true;
                if (describe)
                {
                    result.description
                        = Progmasoft::Catch3::Detail::DescribeArguments(
                            *values);
                }

                CoverageTraceScope trace;
                bool originalThrew = false;
                std::string originalExType;
                std::string originalExMsg;
                const auto originalOut
                    = Detail::InvokeForComparison(originalFn,
                                                  std::as_const(*values),
                                                  originalThrew,
                                                  originalExType,
                                                  originalExMsg);
                bool mutantThrew = false;
                std::string mutantExType;
                std::string mutantExMsg;
                const auto mutantOut
                    = Detail::InvokeForComparison(mutantFn,
                                                  std::as_const(*values),
                                                  mutantThrew,
                                                  mutantExType,
                                                  mutantExMsg);
                result.coveragePoints = trace.TakePoints();

                if (originalThrew != mutantThrew)
                {
                    result.distinguished = true;
                    if (originalThrew)
                    {
                        result.detail = "original threw ";
                        result.detail += originalExType;
                        result.detail += " (";
                        result.detail += originalExMsg;
                        result.detail += ") while mutant returned";
                    }
                    else
                    {
                        result.detail = "mutant threw ";
                        result.detail += mutantExType;
                        result.detail += " (";
                        result.detail += mutantExMsg;
                        result.detail += ") while original returned";
                    }
                }
                else if (originalThrew
                         && (originalExType != mutantExType
                             || originalExMsg != mutantExMsg))
                {
                    result.distinguished = true;
                    result.detail = "original threw ";
                    result.detail += originalExType;
                    result.detail += " (";
                    result.detail += originalExMsg;
                    result.detail += "), mutant threw ";
                    result.detail += mutantExType;
                    result.detail += " (";
                    result.detail += mutantExMsg;
                    result.detail += ')';
                }
                else if (!originalThrew && originalOut.has_value()
                         && mutantOut.has_value()
                         && !(*originalOut == *mutantOut))
                {
                    result.distinguished = true;
                    result.detail = "original returned ";
                    result.detail += Progmasoft::Catch3::Detail::DescribeValue(
                        *originalOut);
                    result.detail += ", mutant returned ";
                    result.detail += Progmasoft::Catch3::Detail::DescribeValue(
                        *mutantOut);
                }
                return result;
            };
            probes.push_back(std::move(probe));
        }

        return Detail::RunMutationGuidedEngine(options, probes);
    }
} // namespace Canonique::Catch3

/// Records a lightweight coverage point at the current source line for guided
/// test generation.
#define CATCH3_COVERAGE_POINT()                                                \
    ::Canonique::Catch3::RecordCoveragePoint(                                  \
        ::Canonique::Catch3::MakeCoveragePointId(                              \
            __FILE__,                                                          \
            static_cast<std::size_t>(__LINE__),                                \
            0U))

/// Records both true and false outcomes of `condition` at the current source
/// line and evaluates to `static_cast<bool>(condition)`.
#define CATCH3_COVERAGE_BRANCH(condition)                                      \
    ::Canonique::Catch3::RecordCoverageBranch(                                 \
        __FILE__,                                                              \
        static_cast<std::size_t>(__LINE__),                                    \
        static_cast<bool>(condition))
