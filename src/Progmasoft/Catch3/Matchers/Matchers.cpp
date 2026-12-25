// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Matchers/Matchers.hpp>

#include <cstddef>

namespace Catch::Matchers
{
    std::string
    MatcherUntypedBase::toString() const
    {
        return describe();
    }

    std::string
    MatcherUntypedBase::describe() const
    {
        return "Undescribed matcher";
    }

    namespace Detail
    {
        std::string
        FormatJoinedDescriptions(std::string_view separator,
                                 std::string const *first,
                                 std::string const *last)
        {
            const auto count = static_cast<std::size_t>(last - first);
            std::size_t totalLength = 4; // "( " and " )"
            for (auto const *it = first; it != last; ++it)
            {
                totalLength += it->size();
            }
            if (count > 1)
            {
                totalLength += (count - 1) * separator.size();
            }

            std::string result;
            result.reserve(totalLength);
            result.append("( ");
            for (auto const *it = first; it != last; ++it)
            {
                if (it != first)
                {
                    result.append(separator);
                }
                result.append(*it);
            }
            result.append(" )");
            return result;
        }
    } // namespace Detail
} // namespace Catch::Matchers
