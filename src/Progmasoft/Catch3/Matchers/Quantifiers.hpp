// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Templated.hpp>

#include <string>
#include <utility>

namespace Catch::Matchers
{
    /// Matches ranges where every element satisfies a nested matcher.
    template <typename Matcher>
    class AllMatchMatcher final: public MatcherGenericBase
    {
        Matcher inner_;

    public:
        constexpr explicit AllMatchMatcher(Matcher inner)
            : inner_(std::move(inner))
        {}

        template <typename RangeLike>
        [[nodiscard]] constexpr bool
        match(RangeLike &&range) const
        {
            for (auto &&item : range)
            {
                if (!inner_.match(item))
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "all match " + inner_.describe();
        }
    };

    /// Matches ranges where no element satisfies a nested matcher.
    template <typename Matcher>
    class NoneMatchMatcher final: public MatcherGenericBase
    {
        Matcher inner_;

    public:
        constexpr explicit NoneMatchMatcher(Matcher inner)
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
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "none match " + inner_.describe();
        }
    };

    /// Matches ranges where at least one element satisfies a nested matcher.
    template <typename Matcher>
    class AnyMatchMatcher final: public MatcherGenericBase
    {
        Matcher inner_;

    public:
        constexpr explicit AnyMatchMatcher(Matcher inner)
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
            return "any match " + inner_.describe();
        }
    };

    /// Matches ranges whose elements all convert to `true`.
    class AllTrueMatcher final: public MatcherGenericBase
    {
    public:
        template <typename RangeLike>
        [[nodiscard]] constexpr bool
        match(RangeLike &&range) const
        {
            for (auto &&item : range)
            {
                if (!static_cast<bool>(item))
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] std::string
        describe() const override;
    };

    /// Matches ranges where no element converts to `true`.
    class NoneTrueMatcher final: public MatcherGenericBase
    {
    public:
        template <typename RangeLike>
        [[nodiscard]] constexpr bool
        match(RangeLike &&range) const
        {
            for (auto &&item : range)
            {
                if (static_cast<bool>(item))
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] std::string
        describe() const override;
    };

    /// Matches ranges where at least one element converts to `true`.
    class AnyTrueMatcher final: public MatcherGenericBase
    {
    public:
        template <typename RangeLike>
        [[nodiscard]] constexpr bool
        match(RangeLike &&range) const
        {
            for (auto &&item : range)
            {
                if (static_cast<bool>(item))
                {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] std::string
        describe() const override;
    };

    template <typename Matcher>
    [[nodiscard]] constexpr AllMatchMatcher<Matcher>
    AllMatch(Matcher &&matcher)
    {
        return AllMatchMatcher<Matcher>{ std::forward<Matcher>(matcher) };
    }

    template <typename Matcher>
    [[nodiscard]] constexpr NoneMatchMatcher<Matcher>
    NoneMatch(Matcher &&matcher)
    {
        return NoneMatchMatcher<Matcher>{ std::forward<Matcher>(matcher) };
    }

    template <typename Matcher>
    [[nodiscard]] constexpr AnyMatchMatcher<Matcher>
    AnyMatch(Matcher &&matcher)
    {
        return AnyMatchMatcher<Matcher>{ std::forward<Matcher>(matcher) };
    }

    [[nodiscard]] inline CATCH_DESTRUCTOR_CONSTEXPR AllTrueMatcher
    AllTrue()
    {
        return {};
    }

    [[nodiscard]] inline CATCH_DESTRUCTOR_CONSTEXPR NoneTrueMatcher
    NoneTrue()
    {
        return {};
    }

    [[nodiscard]] inline CATCH_DESTRUCTOR_CONSTEXPR AnyTrueMatcher
    AnyTrue()
    {
        return {};
    }
} // namespace Catch::Matchers
