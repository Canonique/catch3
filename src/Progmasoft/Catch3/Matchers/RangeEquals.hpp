// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Internal/IsPermutation.hpp>
#include <Progmasoft/Catch3/Matchers/Templated.hpp>

#include <functional>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>

namespace Catch::Matchers
{
    /// Matches ranges whose elements match a target range in the same order.
    template <typename TargetRangeLike, typename Equality>
    class RangeEqualsMatcher final: public MatcherGenericBase
    {
        TargetRangeLike expected_;
        Equality equals_;

    public:
        template <typename RangeArg, typename PredArg>
        constexpr RangeEqualsMatcher(RangeArg &&expected, PredArg &&equals)
            : expected_(std::forward<RangeArg>(expected))
            , equals_(std::forward<PredArg>(equals))
        {}

        template <typename RangeLike>
        [[nodiscard]] constexpr bool
        match(RangeLike &&candidate) const
        {
            using std::begin;
            using std::end;
            auto leftIt = begin(candidate);
            const auto leftEnd = end(candidate);
            auto rightIt = begin(expected_);
            const auto rightEnd = end(expected_);

            for (; leftIt != leftEnd && rightIt != rightEnd;
                 ++leftIt, ++rightIt)
            {
                if (!equals_(*leftIt, *rightIt))
                {
                    return false;
                }
            }
            return leftIt == leftEnd && rightIt == rightEnd;
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "elements are " + Catch::Detail::stringify(expected_);
        }
    };

    /// Matches ranges that are a permutation of a target range under a
    /// predicate.
    template <typename TargetRangeLike, typename Equality>
    class UnorderedRangeEqualsMatcher final: public MatcherGenericBase
    {
        TargetRangeLike expected_;
        Equality equals_;

    public:
        template <typename RangeArg, typename PredArg>
        constexpr UnorderedRangeEqualsMatcher(RangeArg &&expected,
                                              PredArg &&equals)
            : expected_(std::forward<RangeArg>(expected))
            , equals_(std::forward<PredArg>(equals))
        {}

        template <typename RangeLike>
        [[nodiscard]] constexpr bool
        match(RangeLike &&candidate) const
        {
            using std::begin;
            using std::end;
            return Catch::Detail::is_permutation(begin(expected_),
                                                 end(expected_),
                                                 begin(candidate),
                                                 end(candidate),
                                                 equals_);
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "unordered elements are "
                   + Catch::Detail::stringify(expected_);
        }
    };

    template <typename RangeLike, typename Equality = std::equal_to<>>
    [[nodiscard]] constexpr RangeEqualsMatcher<RangeLike, Equality>
    RangeEquals(RangeLike &&expected, Equality &&equals = std::equal_to<>{})
    {
        return { std::forward<RangeLike>(expected),
                 std::forward<Equality>(equals) };
    }

    template <typename T, typename Equality = std::equal_to<>>
    [[nodiscard]] constexpr RangeEqualsMatcher<std::initializer_list<T>,
                                               Equality>
    RangeEquals(std::initializer_list<T> expected,
                Equality &&equals = std::equal_to<>{})
    {
        return { expected, std::forward<Equality>(equals) };
    }

    template <typename RangeLike, typename Equality = std::equal_to<>>
    [[nodiscard]] constexpr UnorderedRangeEqualsMatcher<RangeLike, Equality>
    UnorderedRangeEquals(RangeLike &&expected,
                         Equality &&equals = std::equal_to<>{})
    {
        return { std::forward<RangeLike>(expected),
                 std::forward<Equality>(equals) };
    }

    template <typename T, typename Equality = std::equal_to<>>
    [[nodiscard]] constexpr UnorderedRangeEqualsMatcher<
        std::initializer_list<T>,
        Equality>
    UnorderedRangeEquals(std::initializer_list<T> expected,
                         Equality &&equals = std::equal_to<>{})
    {
        return { expected, std::forward<Equality>(equals) };
    }
} // namespace Catch::Matchers
