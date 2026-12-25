// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Internal/LifetimeBound.hpp>
#include <Progmasoft/Catch3/Matchers/Matchers.hpp>
#include <array> // Not used here: tests written for Catch2 get it this way.
#include <string>
#include <tuple>
#include <type_traits>

namespace Catch::Matchers
{
    /// A matcher with a `match` of its own shape, usually a template.
    class MatcherGenericBase: public MatcherUntypedBase
    {
    protected:
        std::string
        describe() const override;
    };

    namespace Detail
    {
        /// Matchers of any kind joined by one operator. It refers to its
        /// parts.
        template<typename Junction, typename... Matchers>
        class GenericChain final: public MatcherGenericBase
        {
        public:
            constexpr explicit GenericChain(
                const Matchers &...parts CATCH_ATTR_LIFETIMEBOUND)
                : parts_(parts...)
            {}

            constexpr explicit GenericChain(
                const std::tuple<const Matchers &...> &parts)
                : parts_(parts)
            {}

            GenericChain(const GenericChain &) = delete;
            GenericChain(GenericChain &&) = default;
            GenericChain &
            operator=(const GenericChain &) = delete;
            GenericChain &
            operator=(GenericChain &&) = delete;

            template<typename Arg>
            constexpr bool
            match(Arg &&value) const
            {
                return std::apply(
                    [&value](const Matchers &...part) {
                        if constexpr (Junction::kDecider)
                        {
                            return (static_cast<bool>(part.match(value))
                                    || ...);
                        }
                        else
                        {
                            return (static_cast<bool>(part.match(value))
                                    && ...);
                        }
                    },
                    parts_);
            }

            [[nodiscard]] constexpr const std::tuple<const Matchers &...> &
            Parts() const
            {
                return parts_;
            }

        private:
            std::string
            describe() const override
            {
                return std::apply(
                    [](const Matchers &...part) {
                        return DescribeChain({ part.toString()... },
                                             Junction::kWord);
                    },
                    parts_);
            }

            std::tuple<const Matchers &...> parts_;
        };

        template<typename... Matchers>
        using MatchAllOfGeneric = GenericChain<Conjunction, Matchers...>;
        template<typename... Matchers>
        using MatchAnyOfGeneric = GenericChain<Disjunction, Matchers...>;

        /// The opposite of a generic matcher, which it refers to.
        template<typename Matcher>
        class MatchNotOfGeneric final: public MatcherGenericBase
        {
        public:
            constexpr explicit MatchNotOfGeneric(
                const Matcher &negated CATCH_ATTR_LIFETIMEBOUND)
                : negated_(negated)
            {}

            template<typename Arg>
            constexpr bool
            match(Arg &&value) const
            {
                return !negated_.match(value);
            }

            [[nodiscard]] constexpr const Matcher &
            Negated() const
            {
                return negated_;
            }

        private:
            std::string
            describe() const override
            {
                return "not " + negated_.toString();
            }

            const Matcher &negated_;
        };

        template<typename Junction, typename... Matchers>
        inline constexpr bool
            kBorrowsOperands<GenericChain<Junction, Matchers...>> = true;
        template<typename Matcher>
        inline constexpr bool kBorrowsOperands<MatchNotOfGeneric<Matcher>>
            = true;

        template<typename T>
        inline constexpr bool kIsGenericMatcher
            = std::is_base_of_v<MatcherGenericBase, T>;

        /// Limits the operators below to two matchers, one of them generic.
        template<typename Left, typename Right>
        using EnableIfGenericPair
            = std::enable_if_t<is_matcher_v<Left> && is_matcher_v<Right>
                                   && (kIsGenericMatcher<Left>
                                       || kIsGenericMatcher<Right>),
                               int>;

        /// What a matcher adds to a chain: itself, or its parts if it is a
        /// chain of the same kind, so that chains stay flat.
        template<typename Junction, typename Matcher>
        [[nodiscard]] constexpr std::tuple<const Matcher &>
        PartsOf(const Matcher &matcher)
        {
            return std::tuple<const Matcher &>{ matcher };
        }

        template<typename Junction, typename... Matchers>
        [[nodiscard]] constexpr std::tuple<const Matchers &...>
        PartsOf(const GenericChain<Junction, Matchers...> &chain)
        {
            return chain.Parts();
        }

        template<typename Junction, typename... Matchers>
        [[nodiscard]] constexpr GenericChain<Junction, Matchers...>
        ChainOf(const std::tuple<const Matchers &...> &parts)
        {
            return GenericChain<Junction, Matchers...>{ parts };
        }

        template<typename Junction, typename Left, typename Right>
        [[nodiscard]] constexpr auto
        Link(const Left &left, const Right &right)
        {
            return ChainOf<Junction>(std::tuple_cat(PartsOf<Junction>(left),
                                                    PartsOf<Junction>(right)));
        }
    } // namespace Detail

    // A temporary chain gives up its parts and is gone, so only the other
    // operand is marked as referred to.

    template<typename Left,
             typename Right,
             Detail::EnableIfGenericPair<Left, Right> = 0>
    [[nodiscard]] constexpr auto
    operator&&(const Left &left CATCH_ATTR_LIFETIMEBOUND,
               const Right &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::Link<Detail::Conjunction>(left, right);
    }

    template<typename... Parts,
             typename Right,
             std::enable_if_t<Detail::is_matcher_v<Right>, int> = 0>
    [[nodiscard]] constexpr auto
    operator&&(Detail::MatchAllOfGeneric<Parts...> &&chain,
               const Right &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::Link<Detail::Conjunction>(chain, right);
    }

    template<typename Left,
             typename... Parts,
             std::enable_if_t<Detail::is_matcher_v<Left>, int> = 0>
    [[nodiscard]] constexpr auto
    operator&&(const Left &left CATCH_ATTR_LIFETIMEBOUND,
               Detail::MatchAllOfGeneric<Parts...> &&chain)
    {
        return Detail::Link<Detail::Conjunction>(left, chain);
    }

    template<typename... LeftParts, typename... RightParts>
    [[nodiscard]] constexpr auto
    operator&&(Detail::MatchAllOfGeneric<LeftParts...> &&left,
               Detail::MatchAllOfGeneric<RightParts...> &&right)
    {
        return Detail::Link<Detail::Conjunction>(left, right);
    }

    template<typename Left,
             typename Right,
             Detail::EnableIfGenericPair<Left, Right> = 0>
    [[nodiscard]] constexpr auto
    operator||(const Left &left CATCH_ATTR_LIFETIMEBOUND,
               const Right &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::Link<Detail::Disjunction>(left, right);
    }

    template<typename... Parts,
             typename Right,
             std::enable_if_t<Detail::is_matcher_v<Right>, int> = 0>
    [[nodiscard]] constexpr auto
    operator||(Detail::MatchAnyOfGeneric<Parts...> &&chain,
               const Right &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::Link<Detail::Disjunction>(chain, right);
    }

    template<typename Left,
             typename... Parts,
             std::enable_if_t<Detail::is_matcher_v<Left>, int> = 0>
    [[nodiscard]] constexpr auto
    operator||(const Left &left CATCH_ATTR_LIFETIMEBOUND,
               Detail::MatchAnyOfGeneric<Parts...> &&chain)
    {
        return Detail::Link<Detail::Disjunction>(left, chain);
    }

    template<typename... LeftParts, typename... RightParts>
    [[nodiscard]] constexpr auto
    operator||(Detail::MatchAnyOfGeneric<LeftParts...> &&left,
               Detail::MatchAnyOfGeneric<RightParts...> &&right)
    {
        return Detail::Link<Detail::Disjunction>(left, right);
    }

    template<typename Matcher,
             std::enable_if_t<Detail::kIsGenericMatcher<Matcher>, int> = 0>
    [[nodiscard]] constexpr Detail::MatchNotOfGeneric<Matcher>
    operator!(const Matcher &negated CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::MatchNotOfGeneric<Matcher>{ negated };
    }

    /// `!!a` is `a` again.
    template<typename Matcher>
    [[nodiscard]] constexpr const Matcher &
    operator!(const Detail::MatchNotOfGeneric<Matcher> &twice
                  CATCH_ATTR_LIFETIMEBOUND)
    {
        return twice.Negated();
    }
} // namespace Catch::Matchers
