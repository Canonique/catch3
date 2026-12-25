// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Canonique/Runner/ChangeImpact.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Canonique::Catch3::Runner
{
    /// Category of a source-level mutation operator.
    enum class MutantKind : std::uint8_t
    {
        /// Flipped comparison operator (`==`, `!=`, `<`, `<=`, `>`, `>=`).
        kComparison,
        /// Flipped logical operator (`&&`, `||`).
        kLogical,
        /// Flipped binary arithmetic operator (`+`, `-`, `*`, `/`).
        kArithmetic,
        /// Changed boolean or integer constant (`true`/`false`, `0`/`1`/`N`).
        kConstant,
        /// Removed standalone call statement (`foo(...);` -> `(void)0;`).
        kRemovedCall,
    };

    /// Outcome of evaluating a single mutant against the test suite.
    enum class MutantStatus : std::uint8_t
    {
        /// Discovered during dry run; not executed.
        kPending,
        /// At least one covering test failed after applying the mutant.
        kKilled,
        /// All covering tests passed after applying the mutant.
        kSurvived,
        /// Test execution exceeded the mutant timeout (counts as detected).
        kTimedOut,
        /// Build failed after applying the mutant (excluded from score).
        kBuildError,
        /// Mutated line had no covering tests in the coverage map.
        kNoCoveringTests,
    };

    /// One candidate source mutation and the tests covering its line.
    struct MutantCandidate final
    {
        std::string id;
        std::filesystem::path file;
        /// 1-based line and column of the mutated token/statement.
        std::size_t line = 0;
        std::size_t column = 0;
        /// 0-based byte offset and length in the original source file.
        std::size_t offset = 0;
        std::size_t length = 0;
        MutantKind kind = MutantKind::kComparison;
        std::string original;
        std::string replacement;
        /// Sorted test names covering this mutated line (empty when no
        /// coverage map was supplied or the line is uncovered).
        std::vector<std::string> coveringTests;
    };

    /// Evaluation result for one mutant.
    struct MutantOutcome final
    {
        MutantCandidate mutant;
        MutantStatus status = MutantStatus::kPending;
        std::int64_t durationMicroseconds = 0;
        std::string detail;
    };

    /// Optional callbacks to override process execution in unit tests or custom
    /// build integrations.
    struct MutationCallbacks final
    {
        /// Rebuilds the test binary after a mutant is written to disk. Returns
        /// true on success; on failure, writes diagnostics to `errorOutput`.
        std::function<bool(std::string &errorOutput)> build;
        /// Runs the covering tests (or full suite) for `mutant` and returns
        /// `kKilled`, `kSurvived`, or `kTimedOut`. Also invoked once before
        /// mutating any files with `mutant.id == "baseline"` to verify that
        /// the unmodified suite passes.
        std::function<MutantStatus(const MutantCandidate &mutant,
                                   std::string &detail)>
            runTests;
        /// Optional interruption predicate polled before each mutation step
        /// and while waiting on child processes (in addition to
        /// SIGINT/SIGTERM).
        std::function<bool()> isInterrupted;
    };

    /// Configuration for a mutation testing run.
    struct MutationOptions final
    {
        /// Files or directories containing C/C++ source files to mutate.
        std::vector<std::filesystem::path> targets;
        /// Working directory for the build command and test binary.
        std::filesystem::path workingDirectory;
        /// Shell command executed to rebuild after each mutation.
        std::string buildCommand;
        /// Path to the test binary to execute after each rebuild.
        std::filesystem::path testBinary;
        /// Optional per-test coverage map restricting mutations to covered
        /// lines and running only covering tests per mutant.
        const CoverageImpactMap *coverageMap = nullptr;
        /// Optional Git changed-line filter restricting mutations to lines
        /// touched by the current diff.
        const std::vector<ChangedFileLines> *changedLines = nullptr;
        /// Maximum number of viable mutants to evaluate (0 = unlimited).
        std::size_t limit = 0;
        /// Per-mutant test timeout (0 disables the timeout).
        std::chrono::milliseconds timeout{ 10000 };
        /// List discovered mutants without modifying files or rebuilding.
        bool dryRun = false;
        MutationCallbacks callbacks;
    };

    /// Aggregate results of a mutation testing run.
    struct MutationReport final
    {
        std::vector<MutantOutcome> outcomes;
        std::vector<std::string> errors;
        std::size_t killed = 0;
        std::size_t survived = 0;
        std::size_t timedOut = 0;
        std::size_t buildErrors = 0;
        std::size_t noCoveringTests = 0;
        bool dryRun = false;

        [[nodiscard]] bool
        Succeeded() const noexcept
        {
            return errors.empty();
        }

        [[nodiscard]] std::size_t
        Detected() const noexcept
        {
            return killed + timedOut;
        }

        [[nodiscard]] std::size_t
        Viable() const noexcept
        {
            return killed + timedOut + survived;
        }

        /// Percentage of viable mutants detected (`[0.0, 100.0]`). Returns
        /// `100.0` when there are no viable mutants.
        [[nodiscard]] double
        MutationScore() const noexcept
        {
            const std::size_t viable = Viable();
            if (viable == 0)
            {
                return 100.0;
            }
            return (static_cast<double>(Detected()) * 100.0)
                   / static_cast<double>(viable);
        }
    };

    [[nodiscard]] std::string_view
    MutantKindName(MutantKind kind) noexcept;

    [[nodiscard]] std::string_view
    MutantStatusName(MutantStatus status) noexcept;

    /// Discovers candidate mutations in `source` (identified by `file`),
    /// skipping comments, literals, preprocessor directives, and template angle
    /// brackets. When `coverageMap` is non-null, attaches covering tests to
    /// each candidate; when `changedLines` is non-null, restricts candidates to
    /// changed lines.
    [[nodiscard]] std::vector<MutantCandidate>
    DiscoverMutantsInSource(const std::filesystem::path &file,
                            std::string_view source,
                            const CoverageImpactMap *coverageMap = nullptr,
                            const std::vector<ChangedFileLines> *changedLines
                            = nullptr);

    /// Returns a copy of `source` with `mutant` applied at its byte span.
    [[nodiscard]] std::string
    ApplyMutantToSource(std::string_view source, const MutantCandidate &mutant);

    /// Runs mutation testing across `options.targets`, always restoring every
    /// mutated source file to its exact original contents before returning.
    [[nodiscard]] MutationReport
    RunMutationTesting(const MutationOptions &options);

    /// Formats a human-readable console summary highlighting surviving mutants
    /// with their source locations.
    [[nodiscard]] std::string
    FormatMutationSummary(const MutationReport &report);

    /// Serializes `report` as version 1 `"format": "catch3-mutation"` JSON.
    [[nodiscard]] std::string
    FormatMutationJson(const MutationReport &report);
} // namespace Canonique::Catch3::Runner
