// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/ToString.hpp>

#include <algorithm>
#include <regex>
#include <string_view>
#include <utility>

namespace Catch::Matchers
{
    namespace
    {
        constexpr char
        AsciiLower(char ch) noexcept
        {
            return (ch >= 'A' && ch <= 'Z')
                       ? static_cast<char>(ch - 'A' + 'a')
                       : ch;
        }

        constexpr bool
        SameChar(char left, char right, CaseSensitive sensitivity) noexcept
        {
            return sensitivity == CaseSensitive::Yes
                       ? left == right
                       : AsciiLower(left) == AsciiLower(right);
        }

        bool
        EqualViews(std::string_view left,
                   std::string_view right,
                   CaseSensitive sensitivity) noexcept
        {
            if (left.size() != right.size())
            {
                return false;
            }
            if (sensitivity == CaseSensitive::Yes)
            {
                return left == right;
            }
            return std::equal(left.begin(),
                              left.end(),
                              right.begin(),
                              [](char a, char b) {
                                  return AsciiLower(a) == AsciiLower(b);
                              });
        }

        constexpr std::string_view
        SensitivityTag(CaseSensitive sensitivity) noexcept
        {
            return sensitivity == CaseSensitive::Yes ? std::string_view{}
                                                     : " (case insensitive)";
        }
    } // namespace

    StringMatcherBase::StringMatcherBase(std::string target,
                                         StringRef operation,
                                         CaseSensitive sensitivity)
        : target_(std::move(target))
        , operation_(operation)
        , sensitivity_(sensitivity)
    {}

    std::string
    StringMatcherBase::describe() const
    {
        const std::string_view op(operation_.data(), operation_.size());
        const std::string_view tag = SensitivityTag(sensitivity_);
        std::string output;
        output.reserve(op.size() + 3 + target_.size() + 1 + tag.size());
        output.append(op);
        output.append(": \"");
        output.append(target_);
        output.push_back('"');
        output.append(tag);
        return output;
    }

    StringEqualsMatcher::StringEqualsMatcher(std::string expected,
                                             CaseSensitive sensitivity)
        : StringMatcherBase(std::move(expected), "equals"_sr, sensitivity)
    {}

    bool
    StringEqualsMatcher::match(std::string const &candidate) const
    {
        return EqualViews(candidate, target_, sensitivity_);
    }

    StringContainsMatcher::StringContainsMatcher(std::string needle,
                                                 CaseSensitive sensitivity)
        : StringMatcherBase(std::move(needle), "contains"_sr, sensitivity)
    {}

    bool
    StringContainsMatcher::match(std::string const &candidate) const
    {
        const std::string_view haystack(candidate);
        const std::string_view needle(target_);
        if (sensitivity_ == CaseSensitive::Yes)
        {
            return haystack.find(needle) != std::string_view::npos;
        }
        if (needle.size() > haystack.size())
        {
            return false;
        }
        const auto pos
            = std::search(haystack.begin(),
                          haystack.end(),
                          needle.begin(),
                          needle.end(),
                          [](char left, char right) {
                              return SameChar(left, right, CaseSensitive::No);
                          });
        return pos != haystack.end() || needle.empty();
    }

    StartsWithMatcher::StartsWithMatcher(std::string prefix,
                                         CaseSensitive sensitivity)
        : StringMatcherBase(std::move(prefix), "starts with"_sr, sensitivity)
    {}

    bool
    StartsWithMatcher::match(std::string const &candidate) const
    {
        const std::string_view view(candidate);
        if (view.size() < target_.size())
        {
            return false;
        }
        return EqualViews(view.substr(0, target_.size()),
                          target_,
                          sensitivity_);
    }

    EndsWithMatcher::EndsWithMatcher(std::string suffix,
                                     CaseSensitive sensitivity)
        : StringMatcherBase(std::move(suffix), "ends with"_sr, sensitivity)
    {}

    bool
    EndsWithMatcher::match(std::string const &candidate) const
    {
        const std::string_view view(candidate);
        if (view.size() < target_.size())
        {
            return false;
        }
        return EqualViews(view.substr(view.size() - target_.size()),
                          target_,
                          sensitivity_);
    }

    RegexMatcher::RegexMatcher(std::string pattern, CaseSensitive sensitivity)
        : pattern_(std::move(pattern))
        , sensitivity_(sensitivity)
    {}

    bool
    RegexMatcher::match(std::string const &candidate) const
    {
        auto syntax = std::regex::ECMAScript;
        if (sensitivity_ == CaseSensitive::No)
        {
            syntax |= std::regex::icase;
        }
        const std::regex compiled(pattern_, syntax);
        return std::regex_match(candidate, compiled);
    }

    std::string
    RegexMatcher::describe() const
    {
        const std::string_view suffix
            = sensitivity_ == CaseSensitive::Yes ? " case sensitively"
                                                 : " case insensitively";
        std::string output = "matches ";
        output.append(Catch::Detail::stringify(pattern_));
        output.append(suffix);
        return output;
    }

    StringEqualsMatcher
    Equals(std::string str, CaseSensitive caseSensitivity)
    {
        return StringEqualsMatcher(std::move(str), caseSensitivity);
    }

    StringContainsMatcher
    ContainsSubstring(std::string str, CaseSensitive caseSensitivity)
    {
        return StringContainsMatcher(std::move(str), caseSensitivity);
    }

    EndsWithMatcher
    EndsWith(std::string str, CaseSensitive caseSensitivity)
    {
        return EndsWithMatcher(std::move(str), caseSensitivity);
    }

    StartsWithMatcher
    StartsWith(std::string str, CaseSensitive caseSensitivity)
    {
        return StartsWithMatcher(std::move(str), caseSensitivity);
    }

    RegexMatcher
    Matches(std::string regex, CaseSensitive caseSensitivity)
    {
        return RegexMatcher(std::move(regex), caseSensitivity);
    }
} // namespace Catch::Matchers
