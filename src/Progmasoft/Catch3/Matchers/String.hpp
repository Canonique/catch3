// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/CaseSensitive.hpp>
#include <Progmasoft/Catch3/Internal/StringRef.hpp>
#include <Progmasoft/Catch3/Matchers/Matchers.hpp>

#include <string>

namespace Catch::Matchers
{
    /// Common base for literal string matchers with configurable case folding.
    class StringMatcherBase: public MatcherBase<std::string>
    {
    protected:
        std::string target_;
        StringRef operation_;
        CaseSensitive sensitivity_;

        StringMatcherBase(std::string target,
                          StringRef operation,
                          CaseSensitive sensitivity);

    public:
        [[nodiscard]] std::string
        describe() const override;
    };

    class StringEqualsMatcher final: public StringMatcherBase
    {
    public:
        StringEqualsMatcher(std::string expected, CaseSensitive sensitivity);

        [[nodiscard]] bool
        match(std::string const &candidate) const override;
    };

    class StringContainsMatcher final: public StringMatcherBase
    {
    public:
        StringContainsMatcher(std::string needle, CaseSensitive sensitivity);

        [[nodiscard]] bool
        match(std::string const &candidate) const override;
    };

    class StartsWithMatcher final: public StringMatcherBase
    {
    public:
        StartsWithMatcher(std::string prefix, CaseSensitive sensitivity);

        [[nodiscard]] bool
        match(std::string const &candidate) const override;
    };

    class EndsWithMatcher final: public StringMatcherBase
    {
    public:
        EndsWithMatcher(std::string suffix, CaseSensitive sensitivity);

        [[nodiscard]] bool
        match(std::string const &candidate) const override;
    };

    class RegexMatcher final: public MatcherBase<std::string>
    {
        std::string pattern_;
        CaseSensitive sensitivity_;

    public:
        RegexMatcher(std::string pattern, CaseSensitive sensitivity);

        [[nodiscard]] bool
        match(std::string const &candidate) const override;

        [[nodiscard]] std::string
        describe() const override;
    };

    /// Matches strings equal to `str`.
    [[nodiscard]] StringEqualsMatcher
    Equals(std::string str, CaseSensitive caseSensitivity = CaseSensitive::Yes);

    /// Matches strings containing `str` as a substring.
    [[nodiscard]] StringContainsMatcher
    ContainsSubstring(std::string str,
                      CaseSensitive caseSensitivity = CaseSensitive::Yes);

    /// Matches strings ending with `str`.
    [[nodiscard]] EndsWithMatcher
    EndsWith(std::string str,
             CaseSensitive caseSensitivity = CaseSensitive::Yes);

    /// Matches strings starting with `str`.
    [[nodiscard]] StartsWithMatcher
    StartsWith(std::string str,
               CaseSensitive caseSensitivity = CaseSensitive::Yes);

    /// Matches strings accepted by ECMAScript regular expression `regex`.
    [[nodiscard]] RegexMatcher
    Matches(std::string regex,
            CaseSensitive caseSensitivity = CaseSensitive::Yes);
} // namespace Catch::Matchers
