// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Templated.hpp>
#include <cstddef>
#include <functional>
#include <iterator>
#include <string>
#include <type_traits>
#include <utility>

namespace Catch::Matchers
{
    class IsEmptyMatcher final: public MatcherGenericBase
    {
    public:
        template<typename Range>
        constexpr bool
        match(Range &&range) const
        {
            using std::empty;
            return empty(range);
        }

    private:
        std::string
        describe() const override;
    };

    class HasSizeMatcher final: public MatcherGenericBase
    {
    public:
        constexpr explicit HasSizeMatcher(std::size_t size)
            : size_(size)
        {}

        template<typename Range>
        constexpr bool
        match(Range &&range) const
        {
            using std::size;
            // equal_to compares a signed size without a warning here.
            return std::equal_to<>{}(size(range), size_);
        }

    private:
        std::string
        describe() const override;

        std::size_t size_;
    };

    /// Matches a range whose size a matcher accepts.
    template<typename Matcher>
    class SizeMatchesMatcher final: public MatcherGenericBase
    {
    public:
        constexpr explicit SizeMatchesMatcher(Matcher &&matcher)
            : matcher_(std::forward<Matcher>(matcher))
        {}

        template<typename Range>
        constexpr bool
        match(Range &&range) const
        {
            using std::size;
            return matcher_.match(size(range));
        }

    private:
        std::string
        describe() const override
        {
            return "size matches " + matcher_.toString();
        }

        Matcher matcher_;
    };

    namespace Detail
    {
        template<typename Matcher>
        inline constexpr bool kBorrowsOperands<SizeMatchesMatcher<Matcher>>
            = kBorrows<Matcher>;
    } // namespace Detail

    [[nodiscard]] inline CATCH_DESTRUCTOR_CONSTEXPR IsEmptyMatcher
    IsEmpty()
    {
        return IsEmptyMatcher{};
    }

    [[nodiscard]] inline CATCH_DESTRUCTOR_CONSTEXPR HasSizeMatcher
    SizeIs(std::size_t size)
    {
        return HasSizeMatcher{ size };
    }

    template<typename Matcher,
             std::enable_if_t<Detail::is_matcher_v<Matcher>, int> = 0>
    [[nodiscard]] constexpr SizeMatchesMatcher<Matcher>
    SizeIs(Matcher &&matcher)
    {
        return SizeMatchesMatcher<Matcher>{ std::forward<Matcher>(matcher) };
    }
} // namespace Catch::Matchers
