// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// Baselines: kept results of an earlier run, and what a run is against them.
/// A file of them is a catch3-bench document and is not trusted. Reading one
/// needs no benchmark engine; comparing does.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "../../Progmasoft/Runner/Expected.hpp"
#include "../../Progmasoft/Runner/Json.hpp"

namespace Canonique::Catch3::Runner
{
    /// What --bench-baseline asks for.
    enum class BenchBaselineAction : std::uint8_t
    {
        kNone,
        /// save:NAME
        kSave,
        /// compare:NAME
        kCompare,
        /// A file of a report.
        kFile,
    };

    /// The value of --bench-baseline, taken apart.
    struct BenchBaselineRequest final
    {
        BenchBaselineAction action = BenchBaselineAction::kNone;
        /// The NAME, or for kFile the path.
        std::string value;
    };

    /// What `text` asks for, or why it asks for nothing that can be done.
    [[nodiscard]] Progmasoft::Catch3::Runner::Expected<BenchBaselineRequest>
    ParseBenchBaseline(std::string_view text);

    /// Whether `name` can be part of a file name on every system.
    [[nodiscard]] bool
    ValidBenchBaselineName(std::string_view name) noexcept;

    /// The file of the baseline `name` of a test binary below `directory`.
    [[nodiscard]] std::filesystem::path
    BenchBaselineFile(const std::filesystem::path &directory,
                      std::string_view binary,
                      std::string_view name);

    /// The limits a file of a report has to keep to be read.
    inline constexpr std::uintmax_t kBenchBaselineBytes = 64U * 1024U * 1024U;
    inline constexpr std::size_t kBenchBaselineItems = 10000;
    inline constexpr std::size_t kBenchBaselineArguments = 64;
    inline constexpr std::size_t kBenchBaselineText = 4096;
    inline constexpr std::size_t kBenchBaselineSamples = 100000;
    inline constexpr std::size_t kBenchBaselineAllSamples = 2000000;

    /// One result of a report, as far as a comparison needs it.
    struct BenchMeasured final
    {
        /// The benchmark and the cell, for people.
        std::string label;
        /// The samples of each process that measured.
        std::vector<std::vector<double>> processes;
        /// Empty when the report does not know the time.
        std::optional<double> nanoseconds;
    };

    /// The results of one report.
    struct BenchMeasurements final
    {
        /// The "platform" of the document; null when it says none.
        Progmasoft::Catch3::Runner::JsonValue platform;
        std::string catch3;
        std::string commit;
        /// By what makes a result the same one in another run.
        std::map<std::string, BenchMeasured> results;
    };

    /// What makes the results of two runs the same one: the test, the
    /// benchmark, the type, the arguments, the threads and the candidate.
    /// Give every result of a document in order.
    class BenchIdentities final
    {
    public:
        struct Identity final
        {
            std::string key;
            std::string label;
        };

        /// The next entry of the document.
        void
        Entry(const Progmasoft::Catch3::Runner::JsonValue &entry);

        /// A result of `cell`, which is in the latest entry.
        [[nodiscard]] Identity
        Result(const Progmasoft::Catch3::Runner::JsonValue &cell,
               const Progmasoft::Catch3::Runner::JsonValue &result);

    private:
        std::map<std::string, std::size_t> entries_;
        std::map<std::string, std::size_t> results_;
        std::string entry_;
        std::string name_;
        /// The name of the entry alone, which a lone candidate has too.
        std::string benchmark_;
    };

    /// The results of a catch3-bench document, or why it cannot be compared
    /// with.
    [[nodiscard]] Progmasoft::Catch3::Runner::Expected<BenchMeasurements>
    ReadBenchMeasurements(
        const Progmasoft::Catch3::Runner::JsonValue &document);

    /// ReadBenchMeasurements of the report in `file`.
    [[nodiscard]] Progmasoft::Catch3::Runner::Expected<BenchMeasurements>
    LoadBenchBaseline(const std::filesystem::path &file);

    /// Write `document` to `file` in one step, if it can be read back.
    [[nodiscard]] Progmasoft::Catch3::Runner::Status
    SaveBenchBaseline(const std::filesystem::path &file,
                      const Progmasoft::Catch3::Runner::JsonValue &document);

    /// What a run is against a baseline, in short.
    struct BenchComparisonSummary final
    {
        std::size_t compared = 0;
        /// Slower, and in a test that may fail the run.
        std::vector<std::string> regressions;
        /// A line for each of those, by the test it is in.
        std::map<std::string, std::vector<std::string>> regressedTests;
        /// Slower, but in a quarantined test.
        std::vector<std::string> quarantined;
        std::vector<std::string> onlyCurrent;
        std::vector<std::string> onlyBaseline;
        /// Why the numbers of the two runs may not compare.
        std::vector<std::string> warnings;
    };

    /// Compare every result of `document`, a document of this run, with the
    /// baseline, and say so in it: a "baselineRun" in each result and one in
    /// the document. `source` names the baseline; the tests named in
    /// `quarantined` fail no run.
    [[nodiscard]] BenchComparisonSummary
    CompareBenchDocument(Progmasoft::Catch3::Runner::JsonValue &document,
                         const BenchMeasurements &baseline,
                         std::string_view source,
                         const std::set<std::string> &quarantined);
} // namespace Canonique::Catch3::Runner
