// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// What the writers of the tables and of CSV read from a catch3-bench
// document. Not part of the interface.

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "../../Progmasoft/Runner/Json.hpp"

namespace Canonique::Catch3::Runner
{
    using Progmasoft::Catch3::Runner::JsonValue;

    /// One result and what it belongs to.
    struct Row final
    {
        const JsonValue *entry = nullptr;
        const JsonValue *cell = nullptr;
        const JsonValue *result = nullptr;
    };

    inline std::vector<Row>
    Rows(const JsonValue &document)
    {
        std::vector<Row> rows;
        for (const auto &entry : document["benchmarks"].Items())
        {
            for (const auto &cell : entry["cells"].Items())
            {
                for (const auto &result : cell["results"].Items())
                {
                    rows.push_back({ &entry, &cell, &result });
                }
            }
        }
        return rows;
    }

    inline bool
    Has(const JsonValue &object, std::string_view key)
    {
        return !object[key].IsNull();
    }

    /// The first names, and how many more there are.
    inline std::string
    Listed(const std::vector<std::string> &names)
    {
        constexpr std::size_t kShown = 20;
        std::string text;
        for (std::size_t index = 0; index < std::min(names.size(), kShown);
             ++index)
        {
            text += (index == 0 ? "" : "; ") + names[index];
        }
        if (names.size() > kShown)
        {
            text += "; and " + std::to_string(names.size() - kShown) + " more";
        }
        return text;
    }

    /// The counter of that name in a result; null when it has none.
    inline const JsonValue &
    Counted(const JsonValue &result, std::string_view name)
    {
        static const auto *none = new JsonValue();
        for (const auto &counter : result["counters"].Items())
        {
            if (counter["name"].AsString() == name)
            {
                return counter;
            }
        }
        return *none;
    }
} // namespace Canonique::Catch3::Runner
