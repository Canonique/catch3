// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Internal/StringManip.hpp>
#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/ToString.hpp>
#include <algorithm>
#include <regex>
#include <string>
#include <utility>

namespace Catch::Matchers
{
    namespace Detail
    {
        bool
        Relates(const std::string &text,
                TextRelation relation,
                const std::string &wanted,
                CaseSensitive caseSensitivity)
        {
            if (caseSensitivity == CaseSensitive::Yes)
            {
                if (relation == TextRelation::kContains)
                {
                    return text.find(wanted) != std::string::npos;
                }
                if (wanted.size() > text.size())
                {
                    return false;
                }
                if (relation == TextRelation::kEquals)
                {
                    return text == wanted;
                }
                if (relation == TextRelation::kStartsWith)
                {
                    return text.compare(0, wanted.size(), wanted) == 0;
                }
                return text.compare(text.size() - wanted.size(),
                                    wanted.size(),
                                    wanted)
                       == 0;
            }
            const auto same = [](char left, char right) {
                return toLower(left) == toLower(right);
            };
            if (relation == TextRelation::kContains)
            {
                // std::search finds nothing in an empty text.
                return wanted.empty()
                       || std::search(text.begin(),
                                      text.end(),
                                      wanted.begin(),
                                      wanted.end(),
                                      same)
                              != text.end();
            }
            if (wanted.size() > text.size())
            {
                return false;
            }
            if (relation == TextRelation::kEndsWith)
            {
                return std::equal(wanted.rbegin(),
                                  wanted.rend(),
                                  text.rbegin(),
                                  same);
            }
            return (relation == TextRelation::kStartsWith
                    || wanted.size() == text.size())
                   && std::equal(wanted.begin(),
                                 wanted.end(),
                                 text.begin(),
                                 same);
        }

        std::string
        DescribeRelation(TextRelation relation,
                         const std::string &wanted,
                         CaseSensitive caseSensitivity)
        {
            std::string description;
            switch (relation)
            {
                case TextRelation::kEquals:
                    description = "equals";
                    break;
                case TextRelation::kContains:
                    description = "contains";
                    break;
                case TextRelation::kStartsWith:
                    description = "starts with";
                    break;
                case TextRelation::kEndsWith:
                    description = "ends with";
                    break;
            }
            description += ": \"" + wanted + '"';
            if (caseSensitivity == CaseSensitive::No)
            {
                description += " (case insensitive)";
            }
            return description;
        }
    } // namespace Detail

    RegexMatcher::RegexMatcher(std::string pattern,
                               CaseSensitive caseSensitivity)
        : pattern_(std::move(pattern))
        , caseSensitivity_(caseSensitivity)
    {}

    bool
    RegexMatcher::match(const std::string &text) const
    {
        auto flags = std::regex::ECMAScript;
        if (caseSensitivity_ == CaseSensitive::No)
        {
            flags |= std::regex::icase;
        }
        return std::regex_match(text, std::regex{ pattern_, flags });
    }

    std::string
    RegexMatcher::describe() const
    {
        return "matches " + ::Catch::Detail::stringify(pattern_)
               + (caseSensitivity_ == CaseSensitive::Yes
                      ? " case sensitively"
                      : " case insensitively");
    }

    StringEqualsMatcher
    Equals(std::string wanted, CaseSensitive caseSensitivity)
    {
        return { std::move(wanted), caseSensitivity };
    }

    StringContainsMatcher
    ContainsSubstring(std::string wanted, CaseSensitive caseSensitivity)
    {
        return { std::move(wanted), caseSensitivity };
    }

    StartsWithMatcher
    StartsWith(std::string wanted, CaseSensitive caseSensitivity)
    {
        return { std::move(wanted), caseSensitivity };
    }

    EndsWithMatcher
    EndsWith(std::string wanted, CaseSensitive caseSensitivity)
    {
        return { std::move(wanted), caseSensitivity };
    }

    RegexMatcher
    Matches(std::string pattern, CaseSensitive caseSensitivity)
    {
        return { std::move(pattern), caseSensitivity };
    }
} // namespace Catch::Matchers
