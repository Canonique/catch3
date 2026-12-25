// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Internal/ContainerNonMembers.hpp>
#include <Progmasoft/Catch3/Matchers/Templated.hpp>

#include <cstddef>
#include <iterator>
#include <string>
#include <type_traits>
#include <utility>

namespace Catch::Matchers
{
    namespace Detail
    {
        template <typename RangeLike>
        constexpr bool
        RangeIsEmpty(RangeLike &&range)
        {
#if defined(CATCH_CONFIG_POLYFILL_NONMEMBER_CONTAINER_ACCESS)
            using Catch::Detail::empty;
#else
            using std::empty;
#endif
            return empty(range);
        }

        template <typename RangeLike>
        constexpr auto
        RangeSize(RangeLike &&range)
        {
#if defined(CATCH_CONFIG_POLYFILL_NONMEMBER_CONTAINER_ACCESS)
            using Catch::Detail::size;
#else
            using std::size;
#endif
            return size(range);
        }
    } // namespace Detail

    /// Matches empty ranges and containers.
    class IsEmptyMatcher final: public MatcherGenericBase
    {
    public:
        template <typename RangeLike>
        [[nodiscard]] constexpr bool
        match(RangeLike &&range) const
        {
            return Detail::RangeIsEmpty(range);
        }

        [[nodiscard]] std::string
        describe() const override;
    };

    /// Matches ranges and containers whose size equals a fixed count.
    class HasSizeMatcher final: public MatcherGenericBase
    {
        std::size_t expectedSize_;

    public:
        constexpr explicit HasSizeMatcher(std::size_t expectedSize)
            : expectedSize_(expectedSize)
        {}

        template <typename RangeLike>
        [[nodiscard]] constexpr bool
        match(RangeLike &&range) const
        {
            return Detail::RangeSize(range) == expectedSize_;
        }

        [[nodiscard]] std::string
        describe() const override;
    };

    /// Matches ranges and containers whose size satisfies another matcher.
    template <typename Matcher>
    class SizeMatchesMatcher final: public MatcherGenericBase
    {
        Matcher inner_;

    public:
        constexpr explicit SizeMatchesMatcher(Matcher inner)
            : inner_(std::move(inner))
        {}

        template <typename RangeLike>
        [[nodiscard]] constexpr bool
        match(RangeLike &&range) const
        {
            return inner_.match(Detail::RangeSize(range));
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "size matches " + inner_.describe();
        }
    };

    [[nodiscard]] inline CATCH_DESTRUCTOR_CONSTEXPR IsEmptyMatcher
    IsEmpty()
    {
        return {};
    }

    [[nodiscard]] inline CATCH_DESTRUCTOR_CONSTEXPR HasSizeMatcher
    SizeIs(std::size_t expectedSize)
    {
        return HasSizeMatcher{ expectedSize };
    }

    template <typename Matcher>
    [[nodiscard]] constexpr std::enable_if_t<Detail::is_matcher_v<Matcher>,
                                             SizeMatchesMatcher<Matcher>>
    SizeIs(Matcher &&matcher)
    {
        return SizeMatchesMatcher<Matcher>{ std::forward<Matcher>(matcher) };
    }
} // namespace Catch::Matchers
