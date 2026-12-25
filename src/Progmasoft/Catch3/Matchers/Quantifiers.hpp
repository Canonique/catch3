// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Contains.hpp>
#include <Progmasoft/Catch3/Matchers/Templated.hpp>
#include <string>
#include <utility>

namespace Catch::Matchers
{
    namespace Detail
    {
        // A quantifier looks for the first element whose answer is kSought,
        // and matches when finding one is kMatchesIfFound.

        struct EveryElement
        {
            static constexpr bool kSought = false;
            static constexpr bool kMatchesIfFound = false;
            static constexpr const char *kMatcherWords = "all match ";
            static constexpr const char *kTruthWords = "contains only true";
        };

        struct NoElement
        {
            static constexpr bool kSought = true;
            static constexpr bool kMatchesIfFound = false;
            static constexpr const char *kMatcherWords = "none match ";
            static constexpr const char *kTruthWords = "contains no true";
        };

        struct SomeElement
        {
            static constexpr bool kSought = true;
            static constexpr bool kMatchesIfFound = true;
            static constexpr const char *kMatcherWords = "any match ";
            static constexpr const char *kTruthWords
                = "contains at least one true";
        };

        template<typename Quantity, typename Range, typename Test>
        [[nodiscard]] constexpr bool
        Quantify(Range &&range, Test test)
        {
            const bool found = AnyElement(range, [&test](auto &&element) {
                return static_cast<bool>(test(element)) == Quantity::kSought;
            });
            return found == Quantity::kMatchesIfFound;
        }

        /// Puts the elements of a range to a matcher.
        template<typename Quantity, typename Matcher>
        class ElementwiseMatcher final: public MatcherGenericBase
        {
        public:
            constexpr explicit ElementwiseMatcher(Matcher &&matcher)
                : matcher_(std::forward<Matcher>(matcher))
            {}

            template<typename Range>
            constexpr bool
            match(Range &&range) const
            {
                return Quantify<Quantity>(range, [this](auto &&element) {
                    return matcher_.match(element);
                });
            }

        private:
            std::string
            describe() const override
            {
                return Quantity::kMatcherWords + matcher_.toString();
            }

            Matcher matcher_;
        };

        template<typename Quantity, typename Matcher>
        inline constexpr bool
            kBorrowsOperands<ElementwiseMatcher<Quantity, Matcher>>
            = kBorrows<Matcher>;

        /// Reads the elements of a range as truth values.
        template<typename Quantity>
        class TruthMatcher final: public MatcherGenericBase
        {
        public:
            template<typename Range>
            constexpr bool
            match(Range &&range) const
            {
                return Quantify<Quantity>(range, [](auto &&element) {
                    return static_cast<bool>(element);
                });
            }

        private:
            std::string
            describe() const override
            {
                return Quantity::kTruthWords;
            }
        };
    } // namespace Detail

    template<typename Matcher>
    using AllMatchMatcher
        = Detail::ElementwiseMatcher<Detail::EveryElement, Matcher>;
    template<typename Matcher>
    using NoneMatchMatcher
        = Detail::ElementwiseMatcher<Detail::NoElement, Matcher>;
    template<typename Matcher>
    using AnyMatchMatcher
        = Detail::ElementwiseMatcher<Detail::SomeElement, Matcher>;

    using AllTrueMatcher = Detail::TruthMatcher<Detail::EveryElement>;
    using NoneTrueMatcher = Detail::TruthMatcher<Detail::NoElement>;
    using AnyTrueMatcher = Detail::TruthMatcher<Detail::SomeElement>;

    template<typename Matcher>
    [[nodiscard]] constexpr AllMatchMatcher<Matcher>
    AllMatch(Matcher &&matcher)
    {
        return AllMatchMatcher<Matcher>{ std::forward<Matcher>(matcher) };
    }

    template<typename Matcher>
    [[nodiscard]] constexpr NoneMatchMatcher<Matcher>
    NoneMatch(Matcher &&matcher)
    {
        return NoneMatchMatcher<Matcher>{ std::forward<Matcher>(matcher) };
    }

    template<typename Matcher>
    [[nodiscard]] constexpr AnyMatchMatcher<Matcher>
    AnyMatch(Matcher &&matcher)
    {
        return AnyMatchMatcher<Matcher>{ std::forward<Matcher>(matcher) };
    }

    [[nodiscard]] inline CATCH_DESTRUCTOR_CONSTEXPR AllTrueMatcher
    AllTrue()
    {
        return AllTrueMatcher{};
    }

    [[nodiscard]] inline CATCH_DESTRUCTOR_CONSTEXPR NoneTrueMatcher
    NoneTrue()
    {
        return NoneTrueMatcher{};
    }

    [[nodiscard]] inline CATCH_DESTRUCTOR_CONSTEXPR AnyTrueMatcher
    AnyTrue()
    {
        return AnyTrueMatcher{};
    }
} // namespace Catch::Matchers
