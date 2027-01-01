// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// What the files of the runner's front end share.

#include <Canonique/Runner/ChangeImpact.hpp>
#include <Progmasoft/Catch3/Results.hpp>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "Catalog.hpp"
#include "Git.hpp"
#include "History.hpp"
#include "Options.hpp"

namespace Progmasoft::Catch3::Runner::Cli
{
    void
    PrintError(const std::string &message);

    [[nodiscard]] std::filesystem::path
    HistoryDirectory(const Runner::Options &options,
                     const std::filesystem::path &program);

    /// The file results are remembered in.
    [[nodiscard]] std::filesystem::path
    HistoryFileOf(const Runner::Options &options,
                  const std::filesystem::path &program,
                  const std::string &programName);

    [[nodiscard]] std::filesystem::path
    SourceDirectory(const Runner::Catalog &catalog);

    [[nodiscard]] std::int64_t
    UnixMilliseconds();

    /// Writes the reports that were asked for; false when one is missing.
    [[nodiscard]] bool
    WriteReports(const Runner::Options &options, const RunResult &run);

    void
    SaveHistory(const std::filesystem::path &file,
                const RunResult &run,
                const std::string &commit,
                const std::string &binaryFingerprint,
                const std::map<std::string, std::string> &fingerprints,
                std::vector<Runner::BenchTimeRecord> benchmarks = {});

    /// `regressed`: a benchmark is slower than in the baseline, which fails
    /// the run as a failed test does.
    [[nodiscard]] int
    ExitCodeOf(const Runner::Options &options,
               const RunResult &run,
               bool reportMissing,
               bool regressed = false);

    [[nodiscard]] bool
    LoadCoverageMapIfRequested(
        const Runner::Options &options,
        std::optional<Canonique::Catch3::Runner::CoverageImpactMap> &out);

    void
    ReadChangesOnce(const Runner::Options &options,
                    const Runner::Catalog &catalog,
                    std::optional<Runner::Changes> &changes,
                    std::vector<std::string> &notes);

    int
    List(const Runner::Options &options,
         const Runner::Catalog &catalog,
         const std::vector<std::size_t> &matched,
         const std::string &programName);

    [[nodiscard]] bool
    ResolveListSelection(
        const Runner::Options &options,
        const Runner::Catalog &catalog,
        const std::filesystem::path &historyFile,
        const Canonique::Catch3::Runner::CoverageImpactMap *coverageMap,
        std::optional<Runner::Changes> &changes,
        std::vector<std::size_t> &matched,
        std::vector<std::string> &notes);

    /// What the history says about the tests: `--analytics`.
    int
    Analytics(const Runner::Options &options,
              const Runner::History &history,
              const std::filesystem::path &file);

    int
    Import(const Runner::Options &options,
           const std::filesystem::path &program,
           const std::string &programName);

    int
    Approve(const Runner::Options &options);

    int
    Mutate(const Runner::Options &options,
           const std::filesystem::path &program);
} // namespace Progmasoft::Catch3::Runner::Cli
