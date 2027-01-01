// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// The reports of the benchmarks of a run. The workers turn each BenchReport
/// into JSON, the only form the other formats are made from, so that all of
/// them say the same. Nothing here needs the benchmark engine.

#include <Canonique/Catch3/Benchmark/Settings.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "../../Progmasoft/Runner/Json.hpp"

namespace Canonique::Catch3::Runner
{
    /// The version of the catch3-bench JSON format.
    inline constexpr int kBenchReportVersion = 1;

    /// `text` with every byte that is not part of well-formed UTF-8 replaced
    /// by U+FFFD.
    [[nodiscard]] std::string
    ValidUtf8(std::string_view text);

    /// A name on one line: control characters show as escapes, so that a name
    /// cannot break a table or steer a terminal.
    [[nodiscard]] std::string
    Visible(std::string_view text);

    /// The catch3-bench document over `entries`, each with its "test".
    [[nodiscard]] Progmasoft::Catch3::Runner::JsonValue
    BenchDocument(std::string_view binary,
                  std::vector<Progmasoft::Catch3::Runner::JsonValue> entries);

    /// The results of a document as a table of aligned text.
    [[nodiscard]] std::string
    BenchTable(const Progmasoft::Catch3::Runner::JsonValue &document,
               BenchCounterMode counters);

    /// The same table in Markdown.
    [[nodiscard]] std::string
    BenchMarkdown(const Progmasoft::Catch3::Runner::JsonValue &document,
                  BenchCounterMode counters);

    /// What a report of failures says of one result that is slower than in
    /// the baseline `source`. `against` is its "baselineRun".
    [[nodiscard]] std::string
    BenchRegressionLine(std::string_view label,
                        std::string_view source,
                        double nanoseconds,
                        const Progmasoft::Catch3::Runner::JsonValue &against);

    /// One line for each result, with the same columns for every run
    /// (RFC 4180).
    [[nodiscard]] std::string
    BenchCsv(const Progmasoft::Catch3::Runner::JsonValue &document);
} // namespace Canonique::Catch3::Runner
