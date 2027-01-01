// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// One catch3-bench entry from those of several processes. The samples are put
// together; what counts them as independent is computed again, and the
// intervals resample processes first, so that the difference between processes
// stays in them.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "BenchmarkEngine.hpp"
#include "BenchmarkResampling.hpp"

namespace Canonique::Catch3::Detail
{
    namespace
    {
        using Progmasoft::Catch3::Runner::JsonValue;

        /// What one process said about the same thing.
        using Parts = std::vector<const JsonValue *>;

        /// What the entry says about every one of its results.
        struct EntrySettings final
        {
            double confidence = 0.95;
            double threshold = 0.03;
            std::uint64_t seed = 0;
            double resolution = 0.0;

            [[nodiscard]] BootstrapOptions
            Bootstrap() const noexcept
            {
                BootstrapOptions options;
                options.confidence = confidence;
                options.seed = seed;
                return options;
            }
        };

        std::vector<double>
        Samples(const JsonValue &result)
        {
            std::vector<double> samples;
            for (const JsonValue &sample : result["sampleNanoseconds"].Items())
            {
                samples.push_back(sample.AsNumber());
            }
            return samples;
        }

        SampleGroups
        Groups(const Parts &results)
        {
            SampleGroups groups;
            for (const JsonValue *result : results)
            {
                groups.push_back(Samples(*result));
            }
            return groups;
        }

        /// Put the members of `fresh` where the first of `keys` was in
        /// `object`, and take out every member of `keys`.
        void
        Replace(JsonValue &object,
                std::initializer_list<std::string_view> keys,
                JsonValue fresh)
        {
            auto &members = object.MutableMembers();
            const auto named = [&keys](const auto &member) {
                return std::find(keys.begin(), keys.end(), member.first)
                       != keys.end();
            };
            const auto offset = std::distance(
                members.begin(),
                std::find_if(members.begin(), members.end(), named));
            members.erase(std::remove_if(members.begin(), members.end(), named),
                          members.end());
            auto &added = fresh.MutableMembers();
            members.insert(
                members.begin()
                    + std::min(offset,
                               static_cast<std::ptrdiff_t>(members.size())),
                std::make_move_iterator(added.begin()),
                std::make_move_iterator(added.end()));
        }

        std::uint64_t
        Sum(const Parts &objects, std::string_view key)
        {
            std::uint64_t sum = 0;
            for (const JsonValue *object : objects)
            {
                sum += (*object)[key].AsUnsigned();
            }
            return sum;
        }

        /// The median of the member `key` over the processes; nothing when
        /// one of them does not know it.
        std::optional<double>
        MedianOf(const Parts &objects, std::string_view key)
        {
            std::vector<double> values;
            for (const JsonValue *object : objects)
            {
                const JsonValue &value = (*object)[key];
                if (!value.IsNumber())
                {
                    return std::nullopt;
                }
                values.push_back(value.AsNumber());
            }
            return Percentile(values, 50.0);
        }

        /// The members `key` of the objects; empty when one lacks it.
        Parts
        Members(const Parts &objects, std::string_view key)
        {
            Parts members;
            for (const JsonValue *object : objects)
            {
                const JsonValue &member = (*object)[key];
                if (member.IsNull())
                {
                    return {};
                }
                members.push_back(&member);
            }
            return members;
        }

        /// The statistics of the pooled samples, as FinishBenchResult has
        /// them for one process.
        BenchResult
        PoolTime(const Parts &parts,
                 const SampleGroups &groups,
                 const EntrySettings &settings)
        {
            BenchResult pooled;
            pooled.samples = Flatten(groups);
            pooled.iterations = (*parts.front())["iterations"].AsUnsigned();
            pooled.epochsWithinOverhead
                = static_cast<std::size_t>(Sum(parts, "epochsWithinOverhead"));
            pooled.epochsBelowResolution
                = static_cast<std::size_t>(Sum(parts, "epochsBelowResolution"));
            pooled.summary = SummarizeSamples(pooled.samples);
            pooled.interval
                = GroupedMedianInterval(groups, settings.Bootstrap());

            DiagnosisOptions diagnosis;
            if (pooled.iterations > 0U)
            {
                diagnosis.granularity
                    = settings.resolution
                      / static_cast<double>(pooled.iterations);
            }
            pooled.diagnosis = DiagnoseSamples(pooled.samples, diagnosis);
            // A trend is one within the run of a process: one after another,
            // processes that differ would look like a trend.
            pooled.diagnosis.drifting = false;
            bool first = true;
            for (const auto &group : groups)
            {
                const SampleDiagnosis own = DiagnoseSamples(group, diagnosis);
                if (first || (own.drifting && !pooled.diagnosis.drifting))
                {
                    pooled.diagnosis.drifting = own.drifting;
                    pooled.diagnosis.driftPValue = own.driftPValue;
                    pooled.diagnosis.driftRelativeChange
                        = own.driftRelativeChange;
                    first = false;
                }
            }

            const std::size_t epochs = pooled.samples.size();
            if (pooled.epochsWithinOverhead > epochs / 2U
                || !(pooled.summary.median > 0.0))
            {
                pooled.timeStatus = BenchTimeStatus::kWithinOverhead;
            }
            else if (pooled.epochsBelowResolution > epochs / 2U)
            {
                pooled.timeStatus = BenchTimeStatus::kBelowResolution;
            }
            else
            {
                pooled.nanosecondsPerIteration = pooled.summary.median;
            }
            return pooled;
        }

        void
        PoolThroughput(JsonValue &object,
                       const Parts &parts,
                       const BenchResult &time,
                       bool threaded)
        {
            JsonValue fresh = JsonValue::Object();
            std::optional<double> rate;
            if (!time.nanosecondsPerIteration)
            {
                fresh.Set("throughputReason", BenchTimeReason(time.timeStatus));
            }
            else if (!threaded)
            {
                rate = 1e9 / *time.nanosecondsPerIteration;
            }
            else
            {
                // All threads together are timed in each process.
                rate = MedianOf(parts, "iterationsPerSecond");
                if (!rate)
                {
                    for (const JsonValue *part : parts)
                    {
                        const JsonValue &reason = (*part)["throughputReason"];
                        if (reason.IsString())
                        {
                            fresh.Set("throughputReason", reason);
                            break;
                        }
                    }
                }
            }
            if (rate && std::isfinite(*rate))
            {
                fresh.Set("iterationsPerSecond", *rate);
                for (const std::string_view key :
                     { std::string_view{ "bytesPerSecond" },
                       std::string_view{ "itemsPerSecond" } })
                {
                    for (const JsonValue *part : parts)
                    {
                        const double own
                            = (*part)["iterationsPerSecond"].AsNumber();
                        if ((*part)[key].IsNumber() && own > 0.0)
                        {
                            fresh.Set(key,
                                      *rate * ((*part)[key].AsNumber() / own));
                            break;
                        }
                    }
                }
            }
            Replace(object,
                    { "iterationsPerSecond",
                      "bytesPerSecond",
                      "itemsPerSecond",
                      "throughputReason" },
                    std::move(fresh));
        }

        void
        PoolAllocations(JsonValue &object, const Parts &parts)
        {
            JsonValue fresh = JsonValue::Object();
            const Parts counted = Members(parts, "allocations");
            if (counted.empty())
            {
                for (const JsonValue *part : parts)
                {
                    const JsonValue &reason = (*part)["allocationsReason"];
                    if (reason.IsString())
                    {
                        fresh.Set("allocationsReason", reason);
                        break;
                    }
                }
            }
            else
            {
                const auto iterations
                    = static_cast<double>(Sum(parts, "totalIterations"));
                JsonValue allocations = JsonValue::Object();
                allocations.Set("count", Sum(counted, "count"));
                for (const std::string_view key :
                     { std::string_view{ "perIteration" },
                       std::string_view{ "freesPerIteration" },
                       std::string_view{ "bytesPerIteration" } })
                {
                    double total = 0.0;
                    for (std::size_t index = 0; index < parts.size(); ++index)
                    {
                        total += (*counted[index])[key].AsNumber()
                                 * static_cast<double>(
                                     (*parts[index])["totalIterations"]
                                         .AsUnsigned());
                    }
                    if (iterations > 0.0 && std::isfinite(total))
                    {
                        allocations.Set(key, total / iterations);
                    }
                }
                if (!Members(counted, "peakLiveBytes").empty())
                {
                    std::uint64_t peak = 0;
                    for (const JsonValue *one : counted)
                    {
                        peak = std::max(peak,
                                        (*one)["peakLiveBytes"].AsUnsigned());
                    }
                    allocations.Set("peakLiveBytes", peak);
                }
                fresh.Set("allocations", std::move(allocations));
            }
            Replace(object,
                    { "allocations", "allocationsReason" },
                    std::move(fresh));
        }

        /// The counter `index` of every process as one; that of the first
        /// process without a value when one has none.
        JsonValue
        PoolCounter(const Parts &parts, std::size_t index)
        {
            Parts counters;
            for (const JsonValue *part : parts)
            {
                const auto &items = (*part)["counters"].Items();
                if (index >= items.size())
                {
                    return (*parts.front())["counters"].Items()[index];
                }
                if (!items[index]["perIteration"].IsNumber())
                {
                    return items[index];
                }
                counters.push_back(&items[index]);
            }
            const auto iterations
                = static_cast<double>(Sum(parts, "totalIterations"));
            double total = 0.0;
            double fraction = 1.0;
            bool kernel = false;
            for (std::size_t process = 0; process < parts.size(); ++process)
            {
                const JsonValue &counter = *counters[process];
                total += counter["perIteration"].AsNumber()
                         * static_cast<double>(
                             (*parts[process])["totalIterations"].AsUnsigned());
                fraction = std::min(fraction,
                                    counter["countedFraction"].AsNumber(1.0));
                kernel = kernel || counter["includesKernel"].AsBoolean();
            }
            JsonValue pooled = *counters.front();
            if (iterations > 0.0 && std::isfinite(total))
            {
                pooled.Set("perIteration", total / iterations);
            }
            pooled.Set("includesKernel", kernel);
            pooled.Set("countedFraction", fraction);
            pooled.Set("countedLoops", Sum(counters, "countedLoops"));
            return pooled;
        }

        void
        PoolCounters(JsonValue &object, const Parts &parts)
        {
            JsonValue counters = JsonValue::Array();
            const std::size_t count
                = (*parts.front())["counters"].Items().size();
            for (std::size_t index = 0; index < count; ++index)
            {
                counters.Append(PoolCounter(parts, index));
            }
            object.Set("counters", std::move(counters));

            JsonValue fresh = JsonValue::Object();
            if (const auto ratio = MedianOf(parts, "instructionsPerCycle"))
            {
                fresh.Set("instructionsPerCycle", *ratio);
            }
            Replace(object, { "instructionsPerCycle" }, std::move(fresh));
        }

        /// A thread's summary is over the samples of one process; each number
        /// is the median of that over the processes.
        void
        PoolThreadSummaries(JsonValue &object, const Parts &parts)
        {
            const Parts summaries = Members(parts, "threadSummaries");
            if (summaries.empty())
            {
                Replace(object, { "threadSummaries" }, JsonValue::Object());
                return;
            }
            JsonValue threads = (*parts.front())["threadSummaries"];
            auto &items = threads.MutableItems();
            for (std::size_t thread = 0; thread < items.size(); ++thread)
            {
                Parts own;
                for (const JsonValue *summary : summaries)
                {
                    if (thread < summary->Items().size())
                    {
                        own.push_back(&summary->Items()[thread]);
                    }
                }
                for (auto &[name, value] : items[thread].MutableMembers())
                {
                    if (const auto median = MedianOf(own, name))
                    {
                        value = *median;
                    }
                }
            }
            object.Set("threadSummaries", std::move(threads));
        }

        /// A budget that one process broke, or could not judge, is broken or
        /// unknown.
        void
        PoolBudgets(JsonValue &object, const Parts &parts)
        {
            const auto rank = [](const JsonValue &budget) {
                const std::string &status = budget["status"].AsString();
                if (status == "failed")
                {
                    return 2;
                }
                return status == "passed" ? 0 : 1;
            };
            JsonValue budgets = (*parts.front())["budgets"];
            auto &items = budgets.MutableItems();
            for (std::size_t index = 0; index < items.size(); ++index)
            {
                for (const JsonValue *part : parts)
                {
                    const auto &own = (*part)["budgets"].Items();
                    if (index < own.size()
                        && rank(own[index]) > rank(items[index]))
                    {
                        items[index] = own[index];
                    }
                }
            }
            object.Set("budgets", std::move(budgets));
        }

        JsonValue
        PoolResult(const Parts &parts,
                   const EntrySettings &settings,
                   bool threaded)
        {
            const SampleGroups groups = Groups(parts);
            const BenchResult time = PoolTime(parts, groups, settings);
            JsonValue object = *parts.front();
            object.Set("totalIterations", Sum(parts, "totalIterations"));
            object.Set("samples", time.samples.size());

            JsonValue measured = JsonValue::Object();
            SetBenchTimeMembers(measured, time);
            Replace(object,
                    { "timeStatus",
                      "epochsWithinOverhead",
                      "epochsBelowResolution",
                      "timeReason",
                      "nanosecondsPerIteration",
                      "interval",
                      "intervalReason",
                      "summary",
                      "diagnosis",
                      "diagnosisReason" },
                    std::move(measured));

            PoolThroughput(object, parts, time, threaded);
            PoolAllocations(object, parts);
            PoolCounters(object, parts);
            PoolThreadSummaries(object, parts);
            PoolBudgets(object, parts);

            JsonValue pooled = JsonValue::Array();
            for (const auto &group : groups)
            {
                for (const double sample : group)
                {
                    pooled.Append(sample);
                }
            }
            object.Set("sampleNanoseconds", std::move(pooled));
            JsonValue sizes = JsonValue::Array();
            JsonValue medians = JsonValue::Array();
            for (const auto &group : groups)
            {
                sizes.Append(group.size());
                const double median = Percentile(group, 50.0);
                if (std::isfinite(median))
                {
                    medians.Append(median);
                }
            }
            object.Set("processes", parts.size());
            object.Set("processSamples", std::move(sizes));
            object.Set("processMedians", std::move(medians));
            return object;
        }

        /// The comparisons with the baseline of a group, again over the
        /// pooled samples. `results` are the parts of each pooled result.
        void
        CompareAgain(std::vector<JsonValue> &pooled,
                     const std::vector<Parts> &results,
                     const EntrySettings &settings)
        {
            const auto baseline
                = std::find_if(pooled.begin(),
                               pooled.end(),
                               [](const JsonValue &result) {
                                   return result["baseline"].AsBoolean();
                               });
            if (baseline == pooled.end())
            {
                return;
            }
            const auto reference
                = static_cast<std::size_t>(baseline - pooled.begin());
            const SampleGroups first = Groups(results[reference]);
            ComparisonOptions options;
            options.smallestEffect = settings.threshold;
            options.bootstrap = settings.Bootstrap();
            for (std::size_t index = 0; index < pooled.size(); ++index)
            {
                if (index == reference)
                {
                    continue;
                }
                JsonValue &result = pooled[index];
                BenchResult holder;
                if (!pooled[reference]["nanosecondsPerIteration"].IsNumber())
                {
                    holder.comparisonReason
                        = "the time of the baseline is unknown: "
                          + pooled[reference]["timeReason"].AsString();
                }
                else if (!result["nanosecondsPerIteration"].IsNumber())
                {
                    holder.comparisonReason = "the time is unknown: "
                                              + result["timeReason"].AsString();
                }
                else
                {
                    holder.comparison
                        = CompareGroupedSamples(first,
                                                Groups(results[index]),
                                                options);
                }
                JsonValue fresh = JsonValue::Object();
                SetBenchComparisonMembers(fresh, holder);
                Replace(result,
                        { "comparison", "comparisonReason" },
                        std::move(fresh));
            }
        }

        /// The items of the member `key` of every part, those that are the
        /// same thing together: in the order first seen.
        template<typename Key>
        std::vector<Parts>
        Aligned(const Parts &parts, std::string_view key, const Key &identity)
        {
            std::vector<Parts> groups;
            std::map<std::pair<std::string, std::size_t>, std::size_t> found;
            for (const JsonValue *part : parts)
            {
                // Two of one name in one process stay two.
                std::map<std::string, std::size_t> seen;
                for (const JsonValue &item : (*part)[key].Items())
                {
                    const std::string name = identity(item);
                    const auto place
                        = found.emplace(std::make_pair(name, seen[name]++),
                                        groups.size());
                    if (place.second)
                    {
                        groups.emplace_back();
                    }
                    groups[place.first->second].push_back(&item);
                }
            }
            return groups;
        }

        /// What a cell differs from others in, apart from its threads.
        std::string
        CellFamily(const JsonValue &cell)
        {
            return cell["type"].AsString() + '\n'
                   + cell["arguments"].ToString();
        }

        JsonValue
        PoolCell(const Parts &parts, const EntrySettings &settings)
        {
            JsonValue cell = *parts.front();
            cell.Set("epochs", Sum(parts, "epochs"));
            const bool threaded = cell["threads"].IsNumber();
            const std::vector<Parts> results
                = Aligned(parts, "results", [](const JsonValue &result) {
                      return result["name"].AsString();
                  });
            std::vector<JsonValue> pooled;
            pooled.reserve(results.size());
            for (const Parts &result : results)
            {
                pooled.push_back(PoolResult(result, settings, threaded));
            }
            CompareAgain(pooled, results, settings);
            cell.Set("results", JsonValue::Array(std::move(pooled)));
            return cell;
        }

        /// The throughput of each thread as a share of that of one thread,
        /// from the pooled throughputs.
        void
        ScaleAgain(std::vector<JsonValue> &cells)
        {
            for (JsonValue &cell : cells)
            {
                if (!cell["threads"].IsNumber())
                {
                    continue;
                }
                const std::string family = CellFamily(cell);
                const auto single = std::find_if(
                    cells.begin(),
                    cells.end(),
                    [&family](const JsonValue &other) {
                        return other["threads"].AsUnsigned() == 1U
                               && CellFamily(other) == family;
                    });
                if (single == cells.end())
                {
                    continue;
                }
                const double threads = cell["threads"].AsNumber();
                JsonValue results = cell["results"];
                auto &items = results.MutableItems();
                const auto &ones = (*single)["results"].Items();
                for (std::size_t index = 0;
                     index < items.size() && index < ones.size();
                     ++index)
                {
                    JsonValue fresh = JsonValue::Object();
                    const double one
                        = ones[index]["iterationsPerSecond"].AsNumber();
                    const double all
                        = items[index]["iterationsPerSecond"].AsNumber();
                    if (!(one > 0.0))
                    {
                        fresh.Set("scalingReason",
                                  "the throughput with 1 thread is unknown");
                    }
                    else if (!(all > 0.0))
                    {
                        fresh.Set("scalingReason", "the throughput is unknown");
                    }
                    else
                    {
                        fresh.Set("scalingEfficiency", all / (threads * one));
                    }
                    Replace(items[index],
                            { "scalingEfficiency", "scalingReason" },
                            std::move(fresh));
                }
                cell.Set("results", std::move(results));
            }
        }

        JsonValue
        PoolEntry(const Parts &parts)
        {
            const JsonValue &front = *parts.front();
            EntrySettings settings;
            settings.confidence
                = front["confidence"].AsNumber(settings.confidence);
            settings.threshold
                = front["threshold"].AsNumber(settings.threshold);
            settings.seed = ParseBenchSeed(front["seed"].AsString());
            settings.resolution
                = front["clock"]["resolutionNanoseconds"].AsNumber();

            JsonValue entry = front;
            entry.Set("processes", parts.size());
            std::set<std::string> seen;
            JsonValue environment = JsonValue::Array();
            for (const JsonValue *part : parts)
            {
                for (const JsonValue &finding : (*part)["environment"].Items())
                {
                    if (seen.insert(finding.ToString()).second)
                    {
                        environment.Append(finding);
                    }
                }
            }
            entry.Set("environment", std::move(environment));

            std::vector<JsonValue> cells;
            for (const Parts &cell :
                 Aligned(parts, "cells", [](const JsonValue &item) {
                     return CellFamily(item) + '\n'
                            + item["threads"].ToString();
                 }))
            {
                cells.push_back(PoolCell(cell, settings));
            }
            ScaleAgain(cells);
            entry.Set("cells", JsonValue::Array(std::move(cells)));
            return entry;
        }
    } // namespace

    std::uint64_t
    ParseBenchSeed(std::string_view text) noexcept
    {
        std::uint64_t seed = 0;
        for (const char digit : text)
        {
            if (digit < '0' || digit > '9')
            {
                break;
            }
            // Unsigned arithmetic wraps, which is as good a seed.
            seed = seed * 10U + static_cast<std::uint64_t>(digit - '0');
        }
        return seed;
    }

    std::vector<JsonValue>
    PoolBenchEntries(const std::vector<std::vector<JsonValue>> &processes)
    {
        std::vector<JsonValue> holders;
        holders.reserve(processes.size());
        for (const auto &entries : processes)
        {
            JsonValue holder = JsonValue::Object();
            holder.Set("entries", JsonValue::Array(entries));
            holders.push_back(std::move(holder));
        }
        Parts parts;
        for (const JsonValue &holder : holders)
        {
            parts.push_back(&holder);
        }
        std::vector<JsonValue> pooled;
        for (const Parts &entry :
             Aligned(parts, "entries", [](const JsonValue &item) {
                 return item["name"].AsString();
             }))
        {
            pooled.push_back(PoolEntry(entry));
        }
        return pooled;
    }
} // namespace Canonique::Catch3::Detail
