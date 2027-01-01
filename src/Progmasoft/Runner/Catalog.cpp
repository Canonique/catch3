// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Progmasoft/Catch3/Interfaces/IConfig.hpp>
#include <Progmasoft/Catch3/Interfaces/IRegistryHub.hpp>
#include <Progmasoft/Catch3/Interfaces/ITestCaseRegistry.hpp>
#include <Progmasoft/Catch3/Internal/TestCaseRegistryImpl.hpp>
#include <Progmasoft/Catch3/TestCaseInfo.hpp>
#include <Progmasoft/Catch3/TestSpec.hpp>
#include <algorithm>
#include <cmath>
#include <iterator>
#include <unordered_map>

#include "Catalog.hpp"
#include "Hash.hpp"
#include "Options.hpp"

namespace Progmasoft::Catch3::Runner
{
    namespace
    {
        std::optional<double>
        ParseSeconds(std::string_view text)
        {
            if (text.empty())
            {
                return std::nullopt;
            }
            double value = 0.0;
            double scale = 0.0;
            for (const char character : text)
            {
                if (character == '.' && scale <= 0.0)
                {
                    scale = 1.0;
                    continue;
                }
                if (character < '0' || character > '9')
                {
                    return std::nullopt;
                }
                if (scale > 0.0)
                {
                    scale /= 10.0;
                    value += (character - '0') * scale;
                }
                else
                {
                    value = value * 10.0 + (character - '0');
                }
            }
            return value;
        }

        bool
        HasPrefix(std::string_view text, std::string_view prefix)
        {
            return text.substr(0, prefix.size()) == prefix;
        }

        Status
        ApplyRunnerTag(TestEntry &entry, const std::string &tag)
        {
            const auto where = [&] {
                return "test '" + entry.name + "' at " + entry.file + ":"
                       + std::to_string(entry.line);
            };
            if (tag == "!serial")
            {
                entry.serial = true;
            }
            else if (tag == "!isolated")
            {
                entry.isolated = true;
            }
            else if (tag == "!quarantine")
            {
                entry.quarantined = true;
            }
            else if (HasPrefix(tag, "!resource:"))
            {
                entry.resources.push_back(tag.substr(10));
            }
            else if (HasPrefix(tag, "!depends:"))
            {
                entry.dependsOn.push_back(tag.substr(9));
            }
            else if (HasPrefix(tag, "!timeout:"))
            {
                const auto seconds = ParseSeconds(tag.substr(9));
                if (!seconds || *seconds > 1e7)
                {
                    return Error{ "[" + tag + "] of " + where()
                                  + " needs a number of seconds, such as "
                                    "[!timeout:30]" };
                }
                entry.timeout = std::chrono::milliseconds{ std::llround(
                    *seconds * 1000.0) };
            }
            else if (HasPrefix(tag, "!retries:"))
            {
                const auto count = ParseSeconds(tag.substr(9));
                if (!count || *count > 100 || std::floor(*count) < *count)
                {
                    return Error{ "[" + tag + "] of " + where()
                                  + " needs a whole number up to 100, such as "
                                    "[!retries:3]" };
                }
                entry.retries = static_cast<unsigned>(*count);
            }
            return Status::Ok();
        }
        bool
        EqualsIgnoreCase(std::string_view lhs, std::string_view rhs) noexcept
        {
            if (lhs.size() != rhs.size())
            {
                return false;
            }
            for (std::size_t i = 0; i < lhs.size(); ++i)
            {
                unsigned char a = static_cast<unsigned char>(lhs[i]);
                unsigned char b = static_cast<unsigned char>(rhs[i]);
                if (a >= 'A' && a <= 'Z')
                {
                    a = static_cast<unsigned char>(a - 'A' + 'a');
                }
                if (b >= 'A' && b <= 'Z')
                {
                    b = static_cast<unsigned char>(b - 'A' + 'a');
                }
                if (a != b)
                {
                    return false;
                }
            }
            return true;
        }

        Status
        ValidateRunnerTags(const Catch::TestCaseInfo &info)
        {
            for (const auto &tag : info.tags)
            {
                if (!tag.original.empty() && tag.original[0] == '!')
                {
                    const std::string tagStr{ tag.original.data(),
                                              tag.original.size() };
                    if (tagStr == "!benchmark")
                    {
                        continue;
                    }
                    TestEntry dummy;
                    dummy.name = info.name;
                    dummy.file.assign(info.lineInfo.file);
                    dummy.line = info.lineInfo.line;
                    if (auto status = ApplyRunnerTag(dummy, tagStr); !status)
                    {
                        return status;
                    }
                }
            }
            return Status::Ok();
        }

        Status
        CheckDuplicateTestCases(
            const std::vector<Catch::TestCaseHandle> &handles,
            std::unordered_map<std::string_view, std::size_t> &plainNameCounts,
            std::unordered_map<std::string, std::size_t> &classNameCounts)
        {
            plainNameCounts.reserve(handles.size());
            bool anyDuplicateName = false;
            for (const auto &handle : handles)
            {
                const auto &info = handle.getTestCaseInfo();
                if (auto status = ValidateRunnerTags(info); !status)
                {
                    return status;
                }
                if (info.className.empty())
                {
                    if (++plainNameCounts[info.name] > 1)
                    {
                        anyDuplicateName = true;
                    }
                }
                else
                {
                    std::string combined;
                    combined.reserve(info.className.size() + 2
                                     + info.name.size());
                    combined.append(info.className.data(),
                                    info.className.size());
                    combined.append("::");
                    combined.append(info.name);
                    if (++classNameCounts[std::move(combined)] > 1)
                    {
                        anyDuplicateName = true;
                    }
                }
            }
            if (!anyDuplicateName)
            {
                return Status::Ok();
            }
            // Two tests with the same class, name and tags cannot be told apart
            // by any filter, history record or report, so they are refused.
            std::vector<const Catch::TestCaseInfo *> sorted;
            sorted.reserve(handles.size());
            for (const auto &handle : handles)
            {
                sorted.push_back(&handle.getTestCaseInfo());
            }
            std::stable_sort(sorted.begin(),
                             sorted.end(),
                             [](const auto *lhs, const auto *rhs) {
                                 return *lhs < *rhs;
                             });
            const auto duplicate
                = std::adjacent_find(sorted.begin(),
                                     sorted.end(),
                                     [](const auto *lhs, const auto *rhs) {
                                         return *lhs == *rhs;
                                     });
            if (duplicate != sorted.end())
            {
                const auto *first = *duplicate;
                const auto *again = *std::next(duplicate);
                return Error{ "test case \"" + again->name + "\", with tags \""
                              + again->tagsAsString() + "\" already defined.\n"
                              + "\tFirst seen at "
                              + std::string{ first->lineInfo.file } + ":"
                              + std::to_string(first->lineInfo.line) + "\n"
                              + "\tRedefined at "
                              + std::string{ again->lineInfo.file } + ":"
                              + std::to_string(again->lineInfo.line) };
            }
            return Status::Ok();
        }

        Expected<TestEntry>
        BuildTestEntry(
            std::size_t index,
            const Catch::TestCaseInfo &info,
            const std::unordered_map<std::string_view, std::size_t>
                &plainNameCounts,
            const std::unordered_map<std::string, std::size_t> &classNameCounts)
        {
            TestEntry entry;
            entry.index = index;
            entry.name = info.name;
            if (!info.className.empty())
            {
                entry.className.assign(info.className.data(),
                                       info.className.size());
            }
            entry.file.assign(info.lineInfo.file);
            entry.line = info.lineInfo.line;
            entry.hidden = info.isHidden();
            entry.mayFail = info.okToFail() && !info.expectedToFail();
            entry.shouldFail = info.expectedToFail();
            entry.tags.reserve(info.tags.size());
            for (const auto &tag : info.tags)
            {
                entry.tags.emplace_back(tag.original.data(),
                                        tag.original.size());
                const std::string &added = entry.tags.back();
                if (!added.empty() && added.front() == '!')
                {
                    if (added == "!benchmark")
                    {
                        entry.benchmark = true;
                    }
                    else if (auto status = ApplyRunnerTag(entry, added);
                             !status)
                    {
                        return status.GetError();
                    }
                }
            }
            bool duplicateName = false;
            if (entry.className.empty())
            {
                entry.key = entry.name;
                const auto found = plainNameCounts.find(info.name);
                duplicateName
                    = found != plainNameCounts.end() && found->second > 1;
            }
            else
            {
                entry.key.reserve(entry.className.size() + 2
                                  + entry.name.size());
                entry.key.append(entry.className);
                entry.key.append("::");
                entry.key.append(entry.name);
                const auto found = classNameCounts.find(entry.key);
                duplicateName
                    = found != classNameCounts.end() && found->second > 1;
            }
            if (duplicateName)
            {
                entry.key.push_back(' ');
                entry.key.append(info.tagsAsString());
            }
            return entry;
        }
    } // namespace

    Status
    Catalog::ValidateRegistry()
    {
        const auto &handles
            = Catch::getRegistryHub().getTestCaseRegistry().getAllTests();
        std::unordered_map<std::string_view, std::size_t> plainNameCounts;
        std::unordered_map<std::string, std::size_t> classNameCounts;
        return CheckDuplicateTestCases(handles,
                                       plainNameCounts,
                                       classNameCounts);
    }

    Expected<Catalog>
    Catalog::Load()
    {
        Catalog catalog;
        const auto &handles
            = Catch::getRegistryHub().getTestCaseRegistry().getAllTests();
        std::unordered_map<std::string_view, std::size_t> plainNameCounts;
        std::unordered_map<std::string, std::size_t> classNameCounts;
        if (auto status = CheckDuplicateTestCases(handles,
                                                  plainNameCounts,
                                                  classNameCounts);
            !status)
        {
            return status.GetError();
        }
        catalog.handles_ = handles;
        catalog.tests_.reserve(handles.size());
        for (std::size_t index = 0; index < handles.size(); ++index)
        {
            auto entry = BuildTestEntry(index,
                                        handles[index].getTestCaseInfo(),
                                        plainNameCounts,
                                        classNameCounts);
            if (!entry)
            {
                return entry.GetError();
            }
            catalog.tests_.push_back(std::move(*entry));
        }
        return catalog;
    }

    Expected<std::optional<Catalog>>
    Catalog::LoadExact(std::string_view exactName, bool allowThrows)
    {
        const auto &handles
            = Catch::getRegistryHub().getTestCaseRegistry().getAllTests();
        std::unordered_map<std::string_view, std::size_t> plainNameCounts;
        std::unordered_map<std::string, std::size_t> classNameCounts;
        if (auto status = CheckDuplicateTestCases(handles,
                                                  plainNameCounts,
                                                  classNameCounts);
            !status)
        {
            return status.GetError();
        }
        Catalog catalog;
        for (const auto &handle : handles)
        {
            const auto &info = handle.getTestCaseInfo();
            if (!EqualsIgnoreCase(info.name, exactName))
            {
                continue;
            }
            if (info.throws() && !allowThrows)
            {
                continue;
            }
            auto entry = BuildTestEntry(catalog.handles_.size(),
                                        info,
                                        plainNameCounts,
                                        classNameCounts);
            if (!entry)
            {
                return entry.GetError();
            }
            if (!entry->dependsOn.empty())
            {
                // Dependencies need the full catalog to resolve targets.
                return std::optional<Catalog>{ std::nullopt };
            }
            catalog.handles_.push_back(handle);
            catalog.tests_.push_back(std::move(*entry));
        }
        return std::optional<Catalog>{ std::move(catalog) };
    }

    Catalog
    Catalog::FromEntries(std::vector<TestEntry> entries)
    {
        Catalog catalog;
        for (std::size_t index = 0; index < entries.size(); ++index)
        {
            TestEntry &entry = entries[index];
            entry.index = index;
            if (entry.key.empty())
            {
                entry.key = entry.name;
            }
        }
        catalog.tests_ = std::move(entries);
        return catalog;
    }

    const std::string &
    Catalog::Identity() const
    {
        if (identity_.empty())
        {
            Sha256 identity;
            for (const auto &entry : tests_)
            {
                identity.Update(entry.key);
                identity.Update("\n");
            }
            identity_ = identity.HexDigest();
        }
        return identity_;
    }

    const TestEntry *
    Catalog::Find(const std::string &keyOrName) const
    {
        for (const auto &entry : tests_)
        {
            if (entry.key == keyOrName)
            {
                return &entry;
            }
        }
        for (const auto &entry : tests_)
        {
            if (entry.name == keyOrName)
            {
                return &entry;
            }
        }
        return nullptr;
    }

    std::vector<std::size_t>
    Catalog::Match(const Catch::IConfig &config,
                   std::vector<std::string> &unmatched) const
    {
        std::vector<std::size_t> selected;
        const auto &spec = config.testSpec();
        if (!spec.hasFilters())
        {
            for (const auto &entry : tests_)
            {
                if (!entry.hidden
                    && Catch::isThrowSafe(handles_[entry.index], config))
                {
                    selected.push_back(entry.index);
                }
            }
            return selected;
        }
        std::vector<bool> chosen(tests_.size(), false);
        for (const auto &match : spec.matchesByFilter(handles_, config))
        {
            if (match.tests.empty())
            {
                unmatched.push_back(match.name);
            }
            for (const auto *handle : match.tests)
            {
                chosen[static_cast<std::size_t>(handle - handles_.data())]
                    = true;
            }
        }
        for (std::size_t index = 0; index < chosen.size(); ++index)
        {
            if (chosen[index])
            {
                selected.push_back(index);
            }
        }
        return selected;
    }

    void
    Catalog::KeepBenchmarks(const Options &options,
                            std::vector<std::size_t> &selected) const
    {
        if (!options.bench.only)
        {
            return;
        }
        selected.erase(std::remove_if(selected.begin(),
                                      selected.end(),
                                      [this](std::size_t index) {
                                          return !tests_[index].benchmark;
                                      }),
                       selected.end());
    }
} // namespace Progmasoft::Catch3::Runner
