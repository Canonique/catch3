// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace Canonique::Catch3::Runner
{
    /// Changed lines of one file reported by Git since a base revision.
    struct ChangedFileLines final
    {
        /// Absolute path to the changed file (resolved against the checkout
        /// root when available).
        std::filesystem::path file;
        /// Sorted, deduplicated 1-based line numbers in the base revision
        /// affected by modifications or deletions, plus adjacent anchor lines
        /// around pure insertions.
        std::vector<std::size_t> oldLines;
        /// Sorted, deduplicated 1-based line numbers in the working tree
        /// affected by modifications or insertions, plus adjacent anchor lines
        /// around pure deletions.
        std::vector<std::size_t> newLines;
        /// True when line-level hunks are unavailable (such as untracked or
        /// binary files); any test covering the file is considered impacted.
        bool wholeFile = false;
    };

    /// Covered lines of one source file for a single test case.
    struct CoveredFileLines final
    {
        std::filesystem::path file;
        /// Sorted, deduplicated 1-based executed line numbers.
        std::vector<std::size_t> lines;
    };

    /// Per-test coverage record loaded from a version 1 `coverage.json` map.
    struct TestCoverageEntry final
    {
        std::string name;
        std::vector<CoveredFileLines> files;

        /// True when at least one file records one or more executed lines.
        [[nodiscard]] bool
        HasCoveredLines() const noexcept
        {
            for (const auto &file : files)
            {
                if (!file.lines.empty())
                {
                    return true;
                }
            }
            return false;
        }
    };

    /// Per-test coverage map used to match Git changes to impacted tests.
    class CoverageImpactMap final
    {
    public:
        /// Adds or merges one test's covered files and executed lines.
        void
        AddTest(TestCoverageEntry entry);

        /// Returns the coverage entry for `testName`, or `nullptr` if absent.
        [[nodiscard]] const TestCoverageEntry *
        FindTest(const std::string &testName) const noexcept;

        /// All test coverage entries in insertion order.
        [[nodiscard]] const std::vector<TestCoverageEntry> &
        Tests() const noexcept
        {
            return tests_;
        }

        [[nodiscard]] bool
        Empty() const noexcept
        {
            return tests_.empty();
        }

    private:
        std::vector<TestCoverageEntry> tests_;
        std::map<std::string, std::size_t> indexByName_;
    };

    /// Overlap between one test's covered lines and a set of Git changes.
    struct ImpactMatch final
    {
        /// Changed lines (or insertion/deletion anchor lines) hit by the test.
        std::size_t changedLinesHit = 0;
        /// Distinct changed files impacted by the test.
        std::size_t changedFilesHit = 0;
        /// True when impact matched via a whole-file change without line hunks.
        bool wholeFileFallback = false;
        /// First matched changed file, for human-readable selection reasons.
        std::filesystem::path matchedFile;

        [[nodiscard]] bool
        Impacted() const noexcept
        {
            return changedLinesHit > 0 || wholeFileFallback;
        }
    };

    /// Counts recorded while selecting and prioritizing tests for a run.
    struct SelectionSummary final
    {
        std::string selectionMode;
        std::size_t candidates = 0;
        std::size_t selected = 0;
        std::size_t byCoverage = 0;
        std::size_t bySourceFile = 0;
        std::size_t byHistory = 0;
        std::size_t byDependency = 0;
        std::size_t prioritizedByImpact = 0;
    };

    /// Result of loading a version 1 per-test coverage map from disk.
    struct CoverageMapLoadResult final
    {
        CoverageImpactMap map;
        std::string error;

        [[nodiscard]] bool
        Succeeded() const noexcept
        {
            return error.empty();
        }
    };

    /// Parses unified diff output (`git diff --unified=0 --no-renames`) into
    /// per-file changed line ranges resolved against `repoRoot`.
    [[nodiscard]] std::vector<ChangedFileLines>
    ParseUnifiedDiff(std::string_view diffText,
                     const std::filesystem::path &repoRoot = {});

    /// Loads a version 1 per-test coverage map from either a `coverage.json`
    /// file or a `--coverage=DIR` directory containing `coverage.json`.
    [[nodiscard]] CoverageMapLoadResult
    LoadCoverageImpactMap(const std::filesystem::path &path);

    /// Evaluates how strongly `changedFiles` impact the test described by
    /// `coverage`.
    [[nodiscard]] ImpactMatch
    EvaluateTestImpact(const TestCoverageEntry &coverage,
                       const std::vector<ChangedFileLines> &changedFiles);

    /// Formats a human-readable selection reason for a test matched by
    /// coverage of changed lines. Returns empty when `!impact.Impacted()`.
    [[nodiscard]] std::string
    FormatImpactReason(const ImpactMatch &impact);

    /// Combines historical failure probability with change impact into an
    /// effective failure probability in `[0.0, 1.0]`. When there is no change
    /// impact, returns `historicalProbability` unchanged.
    [[nodiscard]] double
    EffectiveFailureProbability(double historicalProbability,
                                const ImpactMatch &impact,
                                bool sourceFileChanged) noexcept;

    /// Computes failures-per-second priority score from effective failure
    /// probability and predicted test duration.
    [[nodiscard]] double
    PrioritizationScore(double effectiveProbability,
                        std::int64_t predictedMicroseconds) noexcept;

    /// Formats the always-reported selection summary note for non-`all`
    /// selections, reminding the user that `--select=all` runs the full suite.
    [[nodiscard]] std::string
    FormatSelectionSummary(const SelectionSummary &summary);

    /// Formats the prioritization note when a full run (`--select=all`) orders
    /// change-impacted tests ahead of untouched tests.
    [[nodiscard]] std::string
    FormatPrioritizationSummary(std::size_t prioritizedByImpact,
                                std::size_t totalTests);
} // namespace Canonique::Catch3::Runner
