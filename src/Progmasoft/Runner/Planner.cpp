// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <algorithm>
#include <cstdio>
#include <functional>
#include <numeric>
#include <random>

#include "Files.hpp"
#include "Hash.hpp"
#include "Json.hpp"
#include "Planner.hpp"

namespace Progmasoft::Catch3::Runner
{
    namespace
    {
        using std::chrono::milliseconds;

        /// The duration assumed for a test never seen before.
        constexpr std::int64_t kUnknownDurationMicroseconds = 500000;

        /// Durations by test key, from a history or from a JSON report, for
        /// balancing shards.
        Expected<std::map<std::string, std::int64_t>>
        LoadDurations(const std::string &path)
        {
            auto text = ReadFile(path);
            if (!text)
            {
                return text.GetError();
            }
            auto json = ParseJson(*text);
            if (!json)
            {
                return json.GetError().Context(path);
            }
            std::map<std::string, std::int64_t> durations;
            const std::string &format = (*json)["format"].AsString();
            if (format == "catch3-history")
            {
                auto history = History::FromJson(*json);
                if (!history)
                {
                    return history.GetError().Context(path);
                }
                for (const auto &[key, test] : history->Tests())
                {
                    if (const auto median = test.DurationPercentile(0.5))
                    {
                        durations[key] = *median;
                    }
                }
            }
            else if (format == "catch3-run")
            {
                for (const auto &test : (*json)["tests"].Items())
                {
                    const std::string key = test["id"].AsString().empty()
                                                ? test["name"].AsString()
                                                : test["id"].AsString();
                    durations[key] = test["durationMicroseconds"].AsInteger();
                }
            }
            else
            {
                return Error{ path
                              + " is neither a Catch3 history nor a "
                                "Catch3 JSON report" };
            }
            return durations;
        }

        std::string
        Percent(double probability)
        {
            char buffer[16];
            std::snprintf(buffer,
                          sizeof(buffer),
                          "%.0f%%",
                          probability * 100.0);
            return buffer;
        }

        /// Finds the root of a set in a union-find forest.
        std::size_t
        Root(std::vector<std::size_t> &parents, std::size_t index)
        {
            while (parents[index] != index)
            {
                parents[index] = parents[parents[index]];
                index = parents[index];
            }
            return index;
        }

        std::string
        SelectionName(Selection selection)
        {
            switch (selection)
            {
                case Selection::kAll:
                    return "all";
                case Selection::kFailed:
                    return "failed";
                case Selection::kChanged:
                    return "changed";
                case Selection::kNew:
                    return "new";
                case Selection::kSmart:
                    return "smart";
            }
            return "all";
        }

        bool
        LineInSorted(const std::vector<std::size_t> &lines, std::size_t line)
        {
            return std::binary_search(lines.begin(), lines.end(), line);
        }

        bool
        SourceLineChanged(
            const std::string &file,
            std::size_t line,
            const std::vector<Canonique::Catch3::Runner::ChangedFileLines>
                &changedFiles)
        {
            for (const auto &changed : changedFiles)
            {
                if (!SameSourceFile(changed.file, file))
                {
                    continue;
                }
                if (changed.wholeFile || LineInSorted(changed.oldLines, line)
                    || LineInSorted(changed.newLines, line))
                {
                    return true;
                }
            }
            return false;
        }
    } // namespace

    unsigned
    StableShard(const std::string &key, unsigned count) noexcept
    {
        if (count <= 1)
        {
            return 0;
        }
        return static_cast<unsigned>(Fnv1a64(key) % count);
    }

    Expected<Plan>
    MakePlan(const Options &options, const PlanInputs &inputs)
    {
        const Catalog &catalog = *inputs.catalog;
        const auto &tests = catalog.Tests();
        const History *history = inputs.history;
        Plan plan;
        plan.unmatchedSpecs = inputs.unmatchedSpecs;
        plan.candidates = inputs.matched.size();

        const auto historyOf
            = [&](const TestEntry &entry) -> const TestHistory * {
            return history == nullptr ? nullptr : history->Find(entry.key);
        };

        std::vector<bool> selected(tests.size(), false);
        std::vector<std::string> reasons(tests.size());
        std::vector<std::optional<std::vector<std::string>>> replayKeys(
            tests.size());
        std::vector<std::optional<std::uint32_t>> replaySeeds(tests.size());

        namespace ChangeImpact = Canonique::Catch3::Runner;
        std::vector<ChangeImpact::ChangedFileLines> effectiveLineChanges;
        bool hasLineGranularity = false;
        if (inputs.changes != nullptr)
        {
            if (!inputs.changes->lineChanges.empty())
            {
                effectiveLineChanges = inputs.changes->lineChanges;
                hasLineGranularity = true;
            }
            else if (!inputs.changes->files.empty())
            {
                effectiveLineChanges.reserve(inputs.changes->files.size());
                for (const auto &file : inputs.changes->files)
                {
                    ChangeImpact::ChangedFileLines entry;
                    entry.file = file;
                    entry.wholeFile = true;
                    effectiveLineChanges.push_back(std::move(entry));
                }
            }
        }

        std::vector<ChangeImpact::ImpactMatch> impacts(tests.size());
        std::vector<bool> sourceChanged(tests.size(), false);
        for (const std::size_t index : inputs.matched)
        {
            if (inputs.changes == nullptr)
            {
                continue;
            }
            const TestEntry &entry = tests[index];
            bool fileChanged = false;
            for (const auto &file : inputs.changes->files)
            {
                if (SameSourceFile(file, entry.file))
                {
                    fileChanged = true;
                    break;
                }
            }
            if (inputs.coverageMap != nullptr)
            {
                if (const auto *covered
                    = inputs.coverageMap->FindTest(entry.name);
                    covered != nullptr && covered->HasCoveredLines())
                {
                    impacts[index] = ChangeImpact::EvaluateTestImpact(
                        *covered,
                        effectiveLineChanges);
                    if (!impacts[index].Impacted() && fileChanged)
                    {
                        sourceChanged[index]
                            = !hasLineGranularity
                              || SourceLineChanged(entry.file,
                                                   entry.line,
                                                   effectiveLineChanges);
                    }
                    continue;
                }
            }
            sourceChanged[index] = fileChanged;
        }

        ChangeImpact::SelectionSummary summary;
        summary.selectionMode = SelectionName(options.selection);
        summary.candidates = inputs.matched.size();

        // 1. Selection.
        if (options.replayFailures)
        {
            if (history != nullptr)
            {
                for (const auto &[key, test] : history->Tests())
                {
                    const TestEntry *entry = catalog.Find(key);
                    if (entry == nullptr || !test.lastFailure)
                    {
                        continue;
                    }
                    selected[entry->index] = true;
                    reasons[entry->index]
                        = "failed in run "
                          + std::to_string(test.lastFailure->run);
                    replayKeys[entry->index] = test.lastFailure->precededBy;
                    replaySeeds[entry->index] = test.lastFailure->seed;
                }
            }
            if (std::none_of(selected.begin(), selected.end(), [](bool b) {
                    return b;
                }))
            {
                plan.notes.emplace_back(
                    "the history holds no failure to replay");
            }
        }
        else
        {
            for (const std::size_t index : inputs.matched)
            {
                const TestEntry &entry = tests[index];
                const TestHistory *past = historyOf(entry);
                const TestRecord *last
                    = past == nullptr ? nullptr : past->Last();
                const bool failedLast
                    = last != nullptr
                      && (IsFailure(last->outcome) || last->flaky);
                const bool isNew = last == nullptr;
                const bool coveredChange = impacts[index].Impacted();
                const bool changed = sourceChanged[index];
                const double probability
                    = past == nullptr ? 0.3 : past->FailureProbability();
                switch (options.selection)
                {
                    case Selection::kAll:
                        selected[index] = true;
                        if (coveredChange)
                        {
                            reasons[index] = ChangeImpact::FormatImpactReason(
                                impacts[index]);
                        }
                        break;
                    case Selection::kFailed:
                        if (failedLast)
                        {
                            selected[index] = true;
                            reasons[index] = last->flaky ? "flaky last run"
                                                         : "failed last run";
                            ++summary.byHistory;
                        }
                        break;
                    case Selection::kNew:
                        if (isNew)
                        {
                            selected[index] = true;
                            reasons[index] = "no earlier result";
                            ++summary.byHistory;
                        }
                        break;
                    case Selection::kChanged:
                        if (coveredChange)
                        {
                            selected[index] = true;
                            reasons[index] = ChangeImpact::FormatImpactReason(
                                impacts[index]);
                            ++summary.byCoverage;
                        }
                        else if (changed)
                        {
                            selected[index] = true;
                            reasons[index] = "its source file changed";
                            ++summary.bySourceFile;
                        }
                        break;
                    case Selection::kSmart:
                        if (coveredChange)
                        {
                            reasons[index] = ChangeImpact::FormatImpactReason(
                                impacts[index]);
                            ++summary.byCoverage;
                        }
                        else if (changed)
                        {
                            reasons[index] = "its source file changed";
                            ++summary.bySourceFile;
                        }
                        else if (failedLast)
                        {
                            reasons[index] = "failed last run";
                            ++summary.byHistory;
                        }
                        else if (isNew)
                        {
                            reasons[index] = "no earlier result";
                            ++summary.byHistory;
                        }
                        else if (probability >= 0.5)
                        {
                            reasons[index] = "likely to fail ("
                                             + Percent(probability) + ")";
                            ++summary.byHistory;
                        }
                        else if (past != nullptr && past->quarantine)
                        {
                            reasons[index] = "in quarantine";
                            ++summary.byHistory;
                        }
                        selected[index] = !reasons[index].empty();
                        break;
                }
            }
        }

        // 2. Dependencies come along, whatever selected the test.
        std::vector<std::vector<std::size_t>> dependencies(tests.size());
        std::vector<std::size_t> pending;
        pending.reserve(tests.size());
        bool anyDependency = false;
        for (std::size_t index = 0; index < tests.size(); ++index)
        {
            if (selected[index])
            {
                if (!tests[index].dependsOn.empty())
                {
                    anyDependency = true;
                }
                pending.push_back(index);
            }
        }
        if (anyDependency)
        {
            while (!pending.empty())
            {
                const std::size_t index = pending.back();
                pending.pop_back();
                for (const auto &name : tests[index].dependsOn)
                {
                    const TestEntry *dependency = catalog.Find(name);
                    if (dependency == nullptr)
                    {
                        return Error{
                            "test '" + tests[index].name + "' depends on '"
                            + name + "', which is not a test of this binary"
                        };
                    }
                    dependencies[index].push_back(dependency->index);
                    if (!selected[dependency->index])
                    {
                        selected[dependency->index] = true;
                        reasons[dependency->index]
                            = "needed by '" + tests[index].name + "'";
                        ++summary.byDependency;
                        pending.push_back(dependency->index);
                    }
                }
            }

            // 3. A cycle can never run.
            std::vector<int> state(tests.size(), 0);
            std::vector<std::size_t> path;
            std::string cycle;
            const std::function<bool(std::size_t)> visit
                = [&](std::size_t index) {
                      state[index] = 1;
                      path.push_back(index);
                      for (const std::size_t next : dependencies[index])
                      {
                          if (state[next] == 1)
                          {
                              const auto start
                                  = std::find(path.begin(), path.end(), next);
                              for (auto at = start; at != path.end(); ++at)
                              {
                                  cycle += "'" + tests[*at].name + "' -> ";
                              }
                              cycle += "'" + tests[next].name + "'";
                              return true;
                          }
                          if (state[next] == 0 && visit(next))
                          {
                              return true;
                          }
                      }
                      path.pop_back();
                      state[index] = 2;
                      return false;
                  };
            for (std::size_t index = 0; index < tests.size(); ++index)
            {
                if (selected[index] && state[index] == 0 && visit(index))
                {
                    return Error{ "the tests depend on each other in a "
                                  "cycle: "
                                  + cycle };
                }
            }
        }

        // 4. Sharding. Tests linked by dependencies stay in one shard.
        if (options.shard.count > 1)
        {
            std::vector<std::size_t> parents(tests.size());
            std::iota(parents.begin(), parents.end(), std::size_t{ 0 });
            for (std::size_t index = 0; index < tests.size(); ++index)
            {
                for (const std::size_t dependency : dependencies[index])
                {
                    parents[Root(parents, index)] = Root(parents, dependency);
                }
            }
            // A group is named by its first key, in registration order.
            std::map<std::size_t, std::vector<std::size_t>> groups;
            for (std::size_t index = 0; index < tests.size(); ++index)
            {
                if (selected[index])
                {
                    groups[Root(parents, index)].push_back(index);
                }
            }
            std::vector<unsigned> shardOf(tests.size(), 0);
            if (!options.shardDurations.empty())
            {
                auto durations = LoadDurations(options.shardDurations);
                if (!durations)
                {
                    return durations.GetError();
                }
                struct Group
                {
                    std::int64_t duration = 0;
                    std::string key;
                    const std::vector<std::size_t> *members = nullptr;
                };
                std::vector<Group> ordered;
                for (const auto &[root, members] : groups)
                {
                    Group group;
                    group.members = &members;
                    group.key = tests[members.front()].key;
                    for (const std::size_t member : members)
                    {
                        const auto found = durations->find(tests[member].key);
                        group.duration += found == durations->end()
                                              ? kUnknownDurationMicroseconds
                                              : found->second;
                    }
                    ordered.push_back(group);
                }
                // Longest first into the least loaded shard balances the
                // shards; the order is total, so every machine agrees.
                std::sort(ordered.begin(),
                          ordered.end(),
                          [](const Group &left, const Group &right) {
                              return left.duration != right.duration
                                         ? left.duration > right.duration
                                         : left.key < right.key;
                          });
                std::vector<std::int64_t> load(options.shard.count, 0);
                for (const auto &group : ordered)
                {
                    const auto least = static_cast<unsigned>(
                        std::min_element(load.begin(), load.end())
                        - load.begin());
                    load[least] += group.duration;
                    for (const std::size_t member : *group.members)
                    {
                        shardOf[member] = least;
                    }
                }
            }
            else
            {
                for (const auto &[root, members] : groups)
                {
                    const unsigned shard
                        = StableShard(tests[members.front()].key,
                                      options.shard.count);
                    for (const std::size_t member : members)
                    {
                        shardOf[member] = shard;
                    }
                }
            }
            for (std::size_t index = 0; index < tests.size(); ++index)
            {
                if (selected[index] && shardOf[index] != options.shard.index)
                {
                    selected[index] = false;
                }
            }
        }

        // 5. Fingerprints, and what an incremental run may keep.
        std::vector<bool> kept(tests.size(), false);
        const bool needFingerprints
            = options.historyEnabled || options.incremental;
        if (needFingerprints)
        {
            for (std::size_t index = 0; index < tests.size(); ++index)
            {
                if (!selected[index])
                {
                    continue;
                }
                const TestEntry &entry = tests[index];
                // The binary holds the test, Catch3 and everything linked
                // statically; declared files and variables come next. Without
                // declared inputs the fingerprint is the one of earlier
                // releases, so their history keeps its results.
                const std::string fingerprint
                    = inputs.inputsFingerprint.empty()
                          ? Sha256Hex(inputs.binaryFingerprint + "\n"
                                      + entry.key)
                          : Sha256Hex(inputs.binaryFingerprint + "\n"
                                      + inputs.inputsFingerprint + "\n"
                                      + entry.key);
                plan.fingerprints[entry.key] = fingerprint;
                if (!options.incremental || options.replayFailures)
                {
                    continue;
                }
                const TestHistory *past = historyOf(entry);
                const TestRecord *last
                    = past == nullptr ? nullptr : past->Last();
                if (last != nullptr && last->outcome == Outcome::kPassed
                    && !last->flaky && last->fingerprint == fingerprint
                    && !(past->quarantine
                         && options.quarantine != QuarantineMode::kOff))
                {
                    kept[index] = true;
                    TestResult result;
                    result.id = entry.key;
                    result.name = entry.name;
                    result.className = entry.className;
                    result.file = entry.file;
                    result.line = entry.line;
                    result.tags = entry.tags;
                    result.outcome = Outcome::kUpToDate;
                    result.selectionReason = reasons[index];
                    plan.kept.push_back(std::move(result));
                }
            }
        }

        // 6. The tests to run, with their limits and predictions.
        std::vector<std::size_t> order;
        order.reserve(tests.size());
        for (std::size_t index = 0; index < tests.size(); ++index)
        {
            if (selected[index] && !kept[index])
            {
                order.push_back(index);
            }
        }
        std::vector<PlannedTest> plannedBySlot;
        plannedBySlot.reserve(order.size());
        std::vector<std::size_t> slotOrder(order.size());
        std::iota(slotOrder.begin(), slotOrder.end(), std::size_t{ 0 });
        for (const std::size_t index : order)
        {
            const TestEntry &entry = tests[index];
            const TestHistory *past = historyOf(entry);
            PlannedTest test;
            test.entry = &entry;
            test.selectionReason = std::move(reasons[index]);
            if (needFingerprints)
            {
                if (const auto found = plan.fingerprints.find(entry.key);
                    found != plan.fingerprints.end())
                {
                    test.fingerprint = found->second;
                }
            }
            const double historicalProbability
                = past == nullptr ? 0.3 : past->FailureProbability();
            test.failureProbability = ChangeImpact::EffectiveFailureProbability(
                historicalProbability,
                impacts[index],
                sourceChanged[index]);
            if (impacts[index].Impacted() || sourceChanged[index])
            {
                ++summary.prioritizedByImpact;
            }
            test.flakyHistory = past != nullptr && past->FlakyEvents(20) > 0;
            const auto median = past == nullptr ? std::nullopt
                                                : past->DurationPercentile(0.5);
            test.predictedMicroseconds
                = median ? *median : kUnknownDurationMicroseconds;

            const milliseconds cap = options.timeoutGiven
                                         ? options.timeout
                                         : milliseconds{ 300000 };
            if (entry.timeout)
            {
                test.timeout = *entry.timeout;
            }
            else if (options.adaptiveTimeout && !entry.benchmark && past
                     && median)
            {
                // Generous enough for a slow machine, tight enough that a
                // hang is noticed long before the global limit.
                const auto p95
                    = past->DurationPercentile(0.95).value_or(*median);
                const auto learned
                    = std::max(p95 * 4, *median * 10) / 1000 + 2000;
                test.timeout
                    = milliseconds{ std::max<std::int64_t>(5000, learned) };
                if (cap.count() > 0 && test.timeout > cap)
                {
                    test.timeout = cap;
                }
                test.timeoutLearned = true;
            }
            else
            {
                test.timeout = cap;
            }

            if (entry.retries)
            {
                test.retryLimit = *entry.retries;
            }
            else
            {
                test.retryLimit = options.retryMode == RetryMode::kOff
                                      ? 0
                                      : options.retries;
            }
            if (options.quarantine != QuarantineMode::kOff)
            {
                if (entry.quarantined)
                {
                    test.quarantined = true;
                    test.quarantineReason = "tagged [!quarantine]";
                }
                else if (past != nullptr && past->quarantine)
                {
                    test.quarantined = true;
                    test.quarantineReason = past->quarantine->reason;
                }
            }
            if (replaySeeds[index])
            {
                test.replaySeed = replaySeeds[index];
            }
            plannedBySlot.push_back(std::move(test));
        }

        // 7. The order the scheduler prefers.
        switch (options.order)
        {
            case Order::kDeclared:
                break;
            case Order::kName:
                std::stable_sort(slotOrder.begin(),
                                 slotOrder.end(),
                                 [&](std::size_t left, std::size_t right) {
                                     return plannedBySlot[left].entry->name
                                            < plannedBySlot[right].entry->name;
                                 });
                break;
            case Order::kRandom:
            {
                std::mt19937 generator{ options.seed };
                std::shuffle(slotOrder.begin(), slotOrder.end(), generator);
                break;
            }
            case Order::kPriority:
            {
                // When neither history nor change-impact data is present, all
                // tests share identical priority and duration predictions so
                // declaration order is already sorted.
                if (history == nullptr && inputs.changes == nullptr
                    && inputs.coverageMap == nullptr)
                {
                    break;
                }
                // Tests likely to fail or impacted by a change go first, the
                // most expected failures per second first, so a failing run
                // fails early. The rest go longest first, which keeps the
                // workers busy until the end.
                const auto risky = [&](std::size_t slot) {
                    return plannedBySlot[slot].failureProbability >= 0.5;
                };
                const auto rate = [&](std::size_t slot) {
                    const auto &test = plannedBySlot[slot];
                    return ChangeImpact::PrioritizationScore(
                        test.failureProbability,
                        test.predictedMicroseconds);
                };
                std::stable_sort(
                    slotOrder.begin(),
                    slotOrder.end(),
                    [&](std::size_t left, std::size_t right) {
                        if (risky(left) != risky(right))
                        {
                            return risky(left);
                        }
                        if (risky(left))
                        {
                            return rate(left) > rate(right);
                        }
                        return plannedBySlot[left].predictedMicroseconds
                               > plannedBySlot[right].predictedMicroseconds;
                    });
                break;
            }
        }
        std::vector<std::size_t> position;
        if (anyDependency)
        {
            position.assign(tests.size(), tests.size());
            for (std::size_t at = 0; at < slotOrder.size(); ++at)
            {
                position[order[slotOrder[at]]] = at;
            }
        }
        std::map<std::string, std::size_t> indexByKey;
        if (options.replayFailures)
        {
            for (const auto &entry : tests)
            {
                indexByKey[entry.key] = entry.index;
            }
        }
        plan.tests.reserve(slotOrder.size());
        for (const std::size_t slot : slotOrder)
        {
            const std::size_t index = order[slot];
            PlannedTest test = std::move(plannedBySlot[slot]);
            if (anyDependency)
            {
                for (const std::size_t dependency : dependencies[index])
                {
                    // A dependency kept as up to date has already passed.
                    if (position[dependency] < tests.size())
                    {
                        test.dependencies.push_back(position[dependency]);
                    }
                }
            }
            if (replayKeys[index])
            {
                std::vector<std::size_t> sequence;
                for (const auto &key : *replayKeys[index])
                {
                    if (const auto found = indexByKey.find(key);
                        found != indexByKey.end())
                    {
                        sequence.push_back(found->second);
                    }
                }
                test.replaySequence = std::move(sequence);
            }
            plan.tests.push_back(std::move(test));
        }

        // 8. Selection and prioritization reporting (never silent).
        summary.selected = plan.tests.size() + plan.kept.size();
        if (!options.replayFailures)
        {
            if (options.selection != Selection::kAll)
            {
                if (options.selection == Selection::kChanged
                    && inputs.changes == nullptr)
                {
                    plan.notes.emplace_back(
                        "Git could not list the changed files, so 0 of "
                        + std::to_string(summary.candidates)
                        + " test(s) selected (--select=changed; pass "
                          "--select=all for a full run)");
                }
                else
                {
                    if (options.selection == Selection::kSmart
                        && inputs.changes == nullptr)
                    {
                        plan.notes.emplace_back(
                            "Git could not list the changed files, so no test "
                            "is selected for a change");
                    }
                    plan.notes.push_back(
                        ChangeImpact::FormatSelectionSummary(summary));
                }
            }
            else if (inputs.coverageMap != nullptr)
            {
                if (inputs.changes == nullptr)
                {
                    plan.notes.emplace_back(
                        "--coverage-map: Git could not list the changed files, "
                        "so change-impact prioritization was skipped");
                }
                else if (options.order == Order::kPriority
                         && summary.prioritizedByImpact > 0)
                {
                    plan.notes.push_back(
                        ChangeImpact::FormatPrioritizationSummary(
                            summary.prioritizedByImpact,
                            plan.tests.size()));
                }
            }
        }
        return plan;
    }
} // namespace Progmasoft::Catch3::Runner
