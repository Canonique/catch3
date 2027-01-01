// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (c) 2026 Progmasoft.

// What reading an option takes that names no option: numbers, and how close a
// mistyped name is to a known one.

#include <algorithm>
#include <clocale>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "Options.hpp"

namespace Progmasoft::Catch3::Runner
{
    std::optional<unsigned long long>
    ParseUnsigned(std::string_view text)
    {
        if (text.empty() || text.size() > 19)
        {
            return std::nullopt;
        }
        unsigned long long value = 0;
        for (const char character : text)
        {
            if (character < '0' || character > '9')
            {
                return std::nullopt;
            }
            value = value * 10 + static_cast<unsigned>(character - '0');
        }
        return value;
    }

    std::optional<double>
    ParseDecimal(std::string_view text)
    {
        // Digits with at most one point: the format the runner writes.
        bool point = false;
        bool digit = false;
        for (const char character : text)
        {
            if (character == '.' && !point)
            {
                point = true;
                continue;
            }
            if (character < '0' || character > '9')
            {
                return std::nullopt;
            }
            digit = true;
        }
        if (!digit || text.size() > 64)
        {
            return std::nullopt;
        }
        // strtod rounds correctly, in the decimal separator of the
        // current locale, which a global constructor may have changed.
        std::string copy{ text };
        const auto at = copy.find('.');
        if (at != std::string::npos)
        {
            const char *separator = std::localeconv()->decimal_point;
            copy.replace(
                at,
                1,
                separator == nullptr || *separator == '\0' ? "." : separator);
        }
        return std::strtod(copy.c_str(), nullptr);
    }

    std::size_t
    EditDistance(std::string_view left, std::string_view right)
    {
        std::vector<std::size_t> previous(right.size() + 1);
        std::vector<std::size_t> current(right.size() + 1);
        for (std::size_t index = 0; index <= right.size(); ++index)
        {
            previous[index] = index;
        }
        for (std::size_t row = 1; row <= left.size(); ++row)
        {
            current[0] = row;
            for (std::size_t column = 1; column <= right.size(); ++column)
            {
                const std::size_t substitution
                    = previous[column - 1]
                      + (left[row - 1] == right[column - 1] ? 0 : 1);
                current[column] = std::min({ previous[column] + 1,
                                             current[column - 1] + 1,
                                             substitution });
            }
            std::swap(previous, current);
        }
        return previous[right.size()];
    }
} // namespace Progmasoft::Catch3::Runner
