// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later

// `--list` and `--list-tags`.

#include <Progmasoft/Catch3/Version.hpp>
#include <algorithm>
#include <cstdio>
#include <map>

#include "History.hpp"
#include "Json.hpp"
#include "Planner.hpp"
#include "RunnerParts.hpp"

namespace Progmasoft::Catch3::Runner::Cli
{
    using Runner::JsonValue;

    namespace
    {
        JsonValue
        Strings(const std::vector<std::string> &values)
        {
            JsonValue array = JsonValue::Array();
            for (const auto &value : values)
            {
                array.Append(value);
            }
            return array;
        }

        /// The discovery protocol: what `--list=json` prints. Its shape is
        /// fixed for a given version; IDE adapters and CMake read it.
        std::string
        ListJson(const Runner::Catalog &catalog,
                 const std::vector<std::size_t> &matched,
                 const std::string &programName)
        {
            JsonValue list = JsonValue::Object();
            list.Set("format", "catch3-tests");
            list.Set("version", 1);
            list.Set("binary", programName);
            list.Set("catch3", kVersion);
            JsonValue tests = JsonValue::Array();
            for (const std::size_t index : matched)
            {
                const auto &entry = catalog.Tests()[index];
                JsonValue test = JsonValue::Object();
                test.Set("id", entry.key);
                test.Set("name", entry.name);
                test.Set("className", entry.className);
                test.Set("file", entry.file);
                test.Set("line", entry.line);
                test.Set("tags", Strings(entry.tags));
                test.Set("hidden", entry.hidden);
                test.Set("serial", entry.serial);
                test.Set("isolated", entry.isolated);
                test.Set("quarantined", entry.quarantined);
                test.Set("resources", Strings(entry.resources));
                test.Set("dependsOn", Strings(entry.dependsOn));
                if (entry.timeout)
                {
                    test.Set("timeoutSeconds",
                             static_cast<double>(entry.timeout->count())
                                 / 1000.0);
                }
                if (entry.retries)
                {
                    test.Set("retries", *entry.retries);
                }
                tests.Append(std::move(test));
            }
            list.Set("tests", std::move(tests));
            return list.ToPrettyString();
        }
    } // namespace

    int
    List(const Runner::Options &options,
         const Runner::Catalog &catalog,
         const std::vector<std::size_t> &matched,
         const std::string &programName)
    {
        if (options.mode == Runner::Mode::kListTags)
        {
            std::map<std::string, std::size_t> counts;
            for (const std::size_t index : matched)
            {
                for (const auto &tag : catalog.Tests()[index].tags)
                {
                    ++counts[tag];
                }
            }
            for (const auto &[tag, count] : counts)
            {
                std::printf("%6zu  [%s]\n", count, tag.c_str());
            }
            std::printf("%zu tag(s)\n", counts.size());
            return 0;
        }
        switch (options.listFormat)
        {
            case Runner::ListFormat::kJson:
                std::fputs(ListJson(catalog, matched, programName).c_str(),
                           stdout);
                break;
            case Runner::ListFormat::kNames:
            {
                std::string out;
                out.reserve(matched.size() * 32);
                for (const std::size_t index : matched)
                {
                    out.append(catalog.Tests()[index].name);
                    out.push_back('\n');
                }
                if (!out.empty())
                {
                    std::fwrite(out.data(), 1, out.size(), stdout);
                }
                break;
            }
            case Runner::ListFormat::kText:
                for (const std::size_t index : matched)
                {
                    const auto &entry = catalog.Tests()[index];
                    std::string tags;
                    for (const auto &tag : entry.tags)
                    {
                        tags += "[" + tag + "]";
                    }
                    std::printf("%s\n    %s:%zu\n",
                                entry.name.c_str(),
                                entry.file.c_str(),
                                entry.line);
                    if (!tags.empty())
                    {
                        std::printf("    %s\n", tags.c_str());
                    }
                }
                std::printf("%zu matching test(s)\n", matched.size());
                break;
        }
        return 0;
    }

    bool
    ResolveListSelection(
        const Runner::Options &options,
        const Runner::Catalog &catalog,
        const std::filesystem::path &historyFile,
        const Canonique::Catch3::Runner::CoverageImpactMap *coverageMap,
        std::optional<Runner::Changes> &changes,
        std::vector<std::size_t> &matched,
        std::vector<std::string> &notes)
    {
        if (options.shard.count <= 1
            && options.selection == Runner::Selection::kAll)
        {
            return true;
        }
        // A shard or selection lists the tests it would run, dependencies
        // included, in registration order.
        Runner::History listHistory;
        const bool needsHistory
            = options.historyEnabled
              && (options.selection == Runner::Selection::kFailed
                  || options.selection == Runner::Selection::kNew
                  || options.selection == Runner::Selection::kSmart);
        if (needsHistory)
        {
            if (auto loaded = Runner::History::Load(historyFile))
            {
                listHistory = std::move(*loaded);
            }
        }
        if (options.selection == Runner::Selection::kChanged
            || options.selection == Runner::Selection::kSmart)
        {
            ReadChangesOnce(options, catalog, changes, notes);
        }
        Runner::PlanInputs inputs;
        inputs.catalog = &catalog;
        inputs.matched = matched;
        inputs.history = needsHistory ? &listHistory : nullptr;
        inputs.changes = changes ? &*changes : nullptr;
        inputs.coverageMap = coverageMap;
        Runner::Options listing = options;
        listing.order = Runner::Order::kDeclared;
        auto plan = Runner::MakePlan(listing, inputs);
        if (!plan)
        {
            PrintError(plan.GetError().Message());
            return false;
        }
        // Write Git errors and selection summaries to stderr so stdout
        // stays machine-readable for --list=names and --list=json while
        // never hiding a narrowed or failed selection.
        for (const auto &note : notes)
        {
            std::fprintf(stderr, "note: %s\n", note.c_str());
        }
        for (const auto &note : plan->notes)
        {
            std::fprintf(stderr, "note: %s\n", note.c_str());
        }
        matched.clear();
        for (const auto &test : plan->tests)
        {
            matched.push_back(test.entry->index);
        }
        std::sort(matched.begin(), matched.end());
        return true;
    }
} // namespace Progmasoft::Catch3::Runner::Cli
