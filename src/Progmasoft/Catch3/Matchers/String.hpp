// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/CaseSensitive.hpp>
#include <Progmasoft/Catch3/Matchers/Matchers.hpp>
#include <cstdint>
#include <string>
#include <utility>

namespace Catch::Matchers
{
    namespace Detail
    {
        enum class TextRelation : std::uint8_t
        {
            kEquals,
            kContains,
            kStartsWith,
            kEndsWith
        };

        /// Whether `text` stands in `relation` to `wanted`.
        [[nodiscard]] bool
        Relates(const std::string &text,
                TextRelation relation,
                const std::string &wanted,
                CaseSensitive caseSensitivity);

        [[nodiscard]] std::string
        DescribeRelation(TextRelation relation,
                         const std::string &wanted,
                         CaseSensitive caseSensitivity);

        /// Compares a string with a given one.
        template<TextRelation kRelation>
        class TextMatcher final: public MatcherBase<std::string>
        {
        public:
            TextMatcher(std::string wanted, CaseSensitive caseSensitivity)
                : wanted_(std::move(wanted))
                , caseSensitivity_(caseSensitivity)
            {}

            bool
            match(const std::string &text) const override
            {
                return Relates(text, kRelation, wanted_, caseSensitivity_);
            }

        private:
            std::string
            describe() const override
            {
                return DescribeRelation(kRelation, wanted_, caseSensitivity_);
            }

            std::string wanted_;
            CaseSensitive caseSensitivity_;
        };
    } // namespace Detail

    using StringEqualsMatcher
        = Detail::TextMatcher<Detail::TextRelation::kEquals>;
    using StringContainsMatcher
        = Detail::TextMatcher<Detail::TextRelation::kContains>;
    using StartsWithMatcher
        = Detail::TextMatcher<Detail::TextRelation::kStartsWith>;
    using EndsWithMatcher
        = Detail::TextMatcher<Detail::TextRelation::kEndsWith>;

    /// Matches a whole string against an ECMAScript regular expression.
    class RegexMatcher final: public MatcherBase<std::string>
    {
    public:
        RegexMatcher(std::string pattern, CaseSensitive caseSensitivity);

        bool
        match(const std::string &text) const override;

    private:
        std::string
        describe() const override;

        std::string pattern_;
        CaseSensitive caseSensitivity_;
    };

    [[nodiscard]] StringEqualsMatcher
    Equals(std::string wanted,
           CaseSensitive caseSensitivity = CaseSensitive::Yes);

    [[nodiscard]] StringContainsMatcher
    ContainsSubstring(std::string wanted,
                      CaseSensitive caseSensitivity = CaseSensitive::Yes);

    [[nodiscard]] StartsWithMatcher
    StartsWith(std::string wanted,
               CaseSensitive caseSensitivity = CaseSensitive::Yes);

    [[nodiscard]] EndsWithMatcher
    EndsWith(std::string wanted,
             CaseSensitive caseSensitivity = CaseSensitive::Yes);

    [[nodiscard]] RegexMatcher
    Matches(std::string pattern,
            CaseSensitive caseSensitivity = CaseSensitive::Yes);
} // namespace Catch::Matchers
