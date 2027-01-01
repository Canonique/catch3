// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// A run against a baseline, result by result. Only a difference the engine's
// comparison calls "slower" is a regression. The single-file distribution has
// the runner but not the benchmark engine, so it compares nothing.

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "BenchmarkBaseline.hpp"
#include "BenchmarkReport.hpp"

#if !defined(CATCH_AMALGAMATED_HPP_INCLUDED)
#    include "../BenchmarkEngine.hpp"
#    include "../BenchmarkResampling.hpp"
#endif

namespace Canonique::Catch3::Runner
{
#if defined(CATCH_AMALGAMATED_HPP_INCLUDED)
    BenchComparisonSummary
    CompareBenchDocument(Progmasoft::Catch3::Runner::JsonValue & /*document*/,
                         const BenchMeasurements & /*baseline*/,
                         std::string_view /*source*/,
                         const std::set<std::string> & /*quarantined*/)
    {
        return {};
    }
#else
    namespace
    {
        using Progmasoft::Catch3::Runner::JsonValue;

        /// The member of an object to change; null when it has none.
        JsonValue *
        Mutable(JsonValue &object, std::string_view key)
        {
            for (auto &[name, value] : object.MutableMembers())
            {
                if (name == key)
                {
                    return &value;
                }
            }
            return nullptr;
        }

        /// The items of an array member to change.
        std::vector<JsonValue> *
        Items(JsonValue &object, std::string_view key)
        {
            JsonValue *member = Mutable(object, key);
            return member != nullptr && member->IsArray()
                       ? &member->MutableItems()
                       : nullptr;
        }

        /// The samples of a result of this run, by process.
        Detail::SampleGroups
        Groups(const JsonValue &result)
        {
            const auto &samples = result["sampleNanoseconds"].Items();
            std::vector<std::size_t> sizes;
            for (const JsonValue &size : result["processSamples"].Items())
            {
                sizes.push_back(static_cast<std::size_t>(size.AsUnsigned()));
            }
            if (sizes.empty())
            {
                sizes.push_back(samples.size());
            }
            Detail::SampleGroups groups;
            std::size_t next = 0;
            for (const std::size_t size : sizes)
            {
                std::vector<double> group;
                for (std::size_t index = 0;
                     index < size && next < samples.size();
                     ++index)
                {
                    group.push_back(samples[next++].AsNumber());
                }
                groups.push_back(std::move(group));
            }
            return groups;
        }

        std::string
        PlatformValue(const JsonValue &platform, std::string_view key)
        {
            const JsonValue &value = platform[key];
            if (value.IsString())
            {
                return Visible(ValidUtf8(value.AsString()));
            }
            return value.IsNumber() ? std::to_string(value.AsInteger())
                                    : std::string{ "unknown" };
        }

        /// Where the two runs were measured differently.
        void
        WarnOfDifferences(const JsonValue &document,
                          const BenchMeasurements &baseline,
                          std::vector<std::string> &warnings)
        {
            const JsonValue &platform = document["platform"];
            if (baseline.platform.IsNull())
            {
                warnings.emplace_back(
                    "the baseline does not say on which machine, compiler and "
                    "build it was measured");
            }
            else
            {
                constexpr std::
                    array<std::pair<std::string_view, std::string_view>, 6>
                        kinds{ {
                            { "processor", "machine (processor)" },
                            { "threads", "machine (hardware threads)" },
                            { "system", "system" },
                            { "architecture", "architecture" },
                            { "compiler", "compiler" },
                            { "build", "build type" },
                        } };
                for (const auto &[key, what] : kinds)
                {
                    const std::string before
                        = PlatformValue(baseline.platform, key);
                    const std::string now = PlatformValue(platform, key);
                    if (before != now)
                    {
                        std::string warning = "another ";
                        warning.append(what)
                            .append(": the baseline has ")
                            .append(before)
                            .append(", this run ")
                            .append(now);
                        warnings.push_back(std::move(warning));
                    }
                }
            }
            const std::string &catch3 = document["catch3"].AsString();
            if (baseline.catch3 != catch3)
            {
                warnings.push_back(
                    "another engine version: the baseline has Catch3 "
                    + (baseline.catch3.empty() ? std::string{ "unknown" }
                                               : baseline.catch3)
                    + ", this run " + catch3);
            }
        }

        struct Comparison final
        {
            Comparison(const BenchMeasurements &before,
                       const std::set<std::string> &excused,
                       std::string name)
                : baseline(before)
                , quarantined(excused)
                , source(std::move(name))
            {}

            const BenchMeasurements &baseline;
            const std::set<std::string> &quarantined;
            std::string source;
            BenchComparisonSummary summary;
            std::set<std::string> seen;
            bool oneSided = false;
            bool single = false;

            /// What `result` is against the baseline, as its "baselineRun".
            JsonValue
            Against(const BenchIdentities::Identity &identity,
                    const JsonValue &entry,
                    const JsonValue &result)
            {
                JsonValue against = JsonValue::Object();
                const auto found = baseline.results.find(identity.key);
                if (found == baseline.results.end())
                {
                    against.Set("reason", "not in the baseline");
                    summary.onlyCurrent.push_back(identity.label);
                    return against;
                }
                seen.insert(identity.key);
                const BenchMeasured &before = found->second;
                if (!result["nanosecondsPerIteration"].IsNumber())
                {
                    against.Set("reason", "the time is unknown");
                    return against;
                }
                if (!before.nanoseconds)
                {
                    against.Set("reason",
                                "the baseline does not know its time");
                    return against;
                }

                ComparisonOptions options;
                options.smallestEffect
                    = entry["threshold"].AsNumber(options.smallestEffect);
                options.bootstrap.confidence = entry["confidence"].AsNumber(
                    options.bootstrap.confidence);
                options.bootstrap.seed
                    = Detail::ParseBenchSeed(entry["seed"].AsString());
                const Detail::SampleGroups now = Groups(result);
                const SampleComparison compared
                    = Detail::CompareGroupedSamples(before.processes,
                                                    now,
                                                    options);
                ++summary.compared;
                oneSided
                    = oneSided
                      || (before.processes.size() > 1U) != (now.size() > 1U);
                single = single
                         || (before.processes.size() <= 1U && now.size() <= 1U);

                against.Set("verdict", ComparisonVerdictName(compared.verdict));
                if (compared.status != StatisticStatus::kOk)
                {
                    against.Set("reason", StatisticStatusName(compared.status));
                }
                against.Set("nanosecondsPerIteration", *before.nanoseconds);
                const auto number
                    = [&against](std::string_view key, double value) {
                          if (std::isfinite(value))
                          {
                              against.Set(key, value);
                          }
                      };
                number("relativeChange", compared.shift.relativeShift);
                number("relativeLower", compared.shift.relativeLower);
                number("relativeUpper", compared.shift.relativeUpper);
                number("shiftNanoseconds", compared.shift.shift);
                number("pValue", compared.mannWhitney.pValue);
                if (std::isfinite(compared.cliffsDelta.delta))
                {
                    against.Set("cliffsDelta", compared.cliffsDelta.delta);
                    against.Set("effectSize",
                                EffectSizeName(compared.cliffsDelta.size));
                }
                against.Set("processes", before.processes.size());
                if (compared.verdict == ComparisonVerdict::kSlower)
                {
                    const std::string &test = entry["test"].AsString();
                    if (quarantined.count(test) != 0U)
                    {
                        summary.quarantined.push_back(identity.label);
                    }
                    else
                    {
                        summary.regressions.push_back(identity.label);
                        summary.regressedTests[test].push_back(
                            BenchRegressionLine(
                                identity.label,
                                source,
                                result["nanosecondsPerIteration"].AsNumber(),
                                against));
                    }
                }
                return against;
            }
        };

        JsonValue
        Names(const std::vector<std::string> &names)
        {
            JsonValue list = JsonValue::Array();
            for (const std::string &name : names)
            {
                list.Append(name);
            }
            return list;
        }
    } // namespace

    BenchComparisonSummary
    CompareBenchDocument(JsonValue &document,
                         const BenchMeasurements &baseline,
                         std::string_view source,
                         const std::set<std::string> &quarantined)
    {
        Comparison comparison(baseline, quarantined, Visible(source));
        if (auto *entries = Items(document, "benchmarks"))
        {
            BenchIdentities identities;
            for (JsonValue &entry : *entries)
            {
                identities.Entry(entry);
                auto *cells = Items(entry, "cells");
                if (cells == nullptr)
                {
                    continue;
                }
                for (JsonValue &cell : *cells)
                {
                    auto *results = Items(cell, "results");
                    if (results == nullptr)
                    {
                        continue;
                    }
                    for (JsonValue &result : *results)
                    {
                        JsonValue against = comparison.Against(
                            identities.Result(cell, result),
                            entry,
                            result);
                        result.Set("baselineRun", std::move(against));
                    }
                }
            }
        }

        BenchComparisonSummary &summary = comparison.summary;
        for (const auto &[key, measured] : baseline.results)
        {
            if (comparison.seen.count(key) == 0U)
            {
                summary.onlyBaseline.push_back(measured.label);
            }
        }
        WarnOfDifferences(document, baseline, summary.warnings);
        if (comparison.oneSided)
        {
            summary.warnings.emplace_back(
                "one side was measured in one process, so what differs from "
                "process to process is not counted for it");
        }

        if (comparison.single)
        {
            summary.warnings.emplace_back(
                "both sides were measured in one process, so chance can look "
                "like a regression; --bench-processes=5 on both sides counts "
                "it");
        }

        JsonValue run = JsonValue::Object();
        run.Set("source", ValidUtf8(source));
        if (!baseline.commit.empty())
        {
            run.Set("commit", baseline.commit);
        }
        run.Set("compared", summary.compared);
        run.Set("regressions", Names(summary.regressions));
        if (!summary.quarantined.empty())
        {
            run.Set("quarantined", Names(summary.quarantined));
        }
        run.Set("onlyCurrent", Names(summary.onlyCurrent));
        run.Set("onlyBaseline", Names(summary.onlyBaseline));
        run.Set("warnings", Names(summary.warnings));
        document.Set("baselineRun", std::move(run));
        return summary;
    }
#endif
} // namespace Canonique::Catch3::Runner
