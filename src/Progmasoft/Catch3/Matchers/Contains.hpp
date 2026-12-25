// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Templated.hpp>

#include <functional>
#include <string>
#include <type_traits>
#include <utility>

namespace Catch::Matchers
{
    /// Matches ranges containing at least one element equal to a target value.
    template <typename T, typename Equality>
    class ContainsElementMatcher final: public MatcherGenericBase
    {
        T target_;
        Equality equals_;

    public:
        template <typename ValueT, typename PredT>
        constexpr ContainsElementMatcher(ValueT &&value, PredT &&equals)
            : target_(std::forward<ValueT>(value))
            , equals_(std::forward<PredT>(equals))
        {}

        template <typename RangeLike>
        [[nodiscard]] constexpr bool
        match(RangeLike &&range) const
        {
            for (auto &&item : range)
            {
                if (equals_(item, target_))
                {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "contains element " + Catch::Detail::stringify(target_);
        }
    };

    /// Matches ranges containing at least one element accepted by a matcher.
    template <typename Matcher>
    class ContainsMatcherMatcher final: public MatcherGenericBase
    {
        Matcher inner_;

    public:
        constexpr explicit ContainsMatcherMatcher(Matcher inner)
            : inner_(std::move(inner))
        {}

        template <typename RangeLike>
        [[nodiscard]] constexpr bool
        match(RangeLike &&range) const
        {
            for (auto &&item : range)
            {
                if (inner_.match(item))
                {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "contains element matching " + inner_.describe();
        }
    };

    template <typename T>
    [[nodiscard]] constexpr std::enable_if_t<
        !Detail::is_matcher_v<T>,
        ContainsElementMatcher<T, std::equal_to<>>>
    Contains(T &&element)
    {
        return { std::forward<T>(element), std::equal_to<>{} };
    }

    template <typename Matcher>
    [[nodiscard]] constexpr std::enable_if_t<Detail::is_matcher_v<Matcher>,
                                             ContainsMatcherMatcher<Matcher>>
    Contains(Matcher &&matcher)
    {
        return ContainsMatcherMatcher<Matcher>{ std::forward<Matcher>(matcher) };
    }

    template <typename T, typename Equality>
    [[nodiscard]] constexpr ContainsElementMatcher<T, Equality>
    Contains(T &&element, Equality &&equals)
    {
        return { std::forward<T>(element), std::forward<Equality>(equals) };
    }
} // namespace Catch::Matchers
