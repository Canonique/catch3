// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Internal/LifetimeBound.hpp>
#include <Progmasoft/Catch3/Internal/StringRef.hpp>
#include <Progmasoft/Catch3/Matchers/Matchers.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace Catch::Matchers
{
    /// Base class for templated matchers whose `match` accepts arbitrary types.
    class MatcherGenericBase: public MatcherUntypedBase
    {
        std::string
        describe() const override;

    public:
        constexpr MatcherGenericBase() = default;
        constexpr MatcherGenericBase(MatcherGenericBase const &) = default;
        constexpr MatcherGenericBase(MatcherGenericBase &&) = default;

        MatcherGenericBase &
        operator=(MatcherGenericBase const &)
            = delete;
        MatcherGenericBase &
        operator=(MatcherGenericBase &&)
            = delete;
    };

    namespace Detail
    {
        template <typename T>
        using DecayedT = std::remove_cv_t<std::remove_reference_t<T>>;

        template <typename T>
        inline constexpr bool is_generic_matcher_v
            = std::is_base_of_v<MatcherGenericBase, DecayedT<T>>;

        template <typename... Ts>
        inline constexpr bool are_generic_matchers_v
            = (is_generic_matcher_v<Ts> && ...);

        template <typename T>
        inline constexpr bool is_matcher_v
            = std::is_base_of_v<MatcherUntypedBase, DecayedT<T>>;

        template <std::size_t LeftSize,
                  std::size_t RightSize,
                  std::size_t... LeftIdx,
                  std::size_t... RightIdx>
        constexpr std::array<void const *, LeftSize + RightSize>
        JoinPointersImpl(std::array<void const *, LeftSize> const &left,
                         std::array<void const *, RightSize> const &right,
                         std::index_sequence<LeftIdx...>,
                         std::index_sequence<RightIdx...>)
        {
            return { { left[LeftIdx]..., right[RightIdx]... } };
        }

        template <std::size_t LeftSize, std::size_t RightSize>
        constexpr std::array<void const *, LeftSize + RightSize>
        JoinPointers(std::array<void const *, LeftSize> const &left,
                     std::array<void const *, RightSize> const &right)
        {
            return JoinPointersImpl(left,
                                    right,
                                    std::make_index_sequence<LeftSize>{},
                                    std::make_index_sequence<RightSize>{});
        }

        template <std::size_t Size>
        constexpr std::array<void const *, Size + 1>
        AppendPointer(std::array<void const *, Size> const &items,
                      void const *extra)
        {
            return JoinPointers(items, std::array<void const *, 1>{ { extra } });
        }

        template <std::size_t Size>
        constexpr std::array<void const *, Size + 1>
        PrependPointer(void const *extra,
                       std::array<void const *, Size> const &items)
        {
            return JoinPointers(std::array<void const *, 1>{ { extra } }, items);
        }

        template <typename... MatcherTs, typename Arg, std::size_t... Idx>
        constexpr bool
        EvaluateAllGeneric(
            Arg &&value,
            std::array<void const *, sizeof...(MatcherTs)> const &entries,
            std::index_sequence<Idx...>)
        {
            return (static_cast<MatcherTs const *>(entries[Idx])->match(value)
                    && ...);
        }

        template <typename... MatcherTs, typename Arg, std::size_t... Idx>
        constexpr bool
        EvaluateAnyGeneric(
            Arg &&value,
            std::array<void const *, sizeof...(MatcherTs)> const &entries,
            std::index_sequence<Idx...>)
        {
            return (static_cast<MatcherTs const *>(entries[Idx])->match(value)
                    || ...);
        }

        template <typename... MatcherTs, std::size_t... Idx>
        std::string
        DescribeGenericComposite(
            std::string_view separator,
            std::array<void const *, sizeof...(MatcherTs)> const &entries,
            std::index_sequence<Idx...>)
        {
            const std::array<std::string, sizeof...(MatcherTs)> rendered{ {
                static_cast<MatcherTs const *>(entries[Idx])->toString()...,
            } };
            return FormatJoinedDescriptions(separator,
                                            rendered.data(),
                                            rendered.data() + rendered.size());
        }

        /// Flattened conjunction of generic (or mixed) matchers.
        template <typename... MatcherTs>
        class MatchAllOfGeneric final: public MatcherGenericBase
        {
            std::array<void const *, sizeof...(MatcherTs)> entries_;

        public:
            MatchAllOfGeneric(MatchAllOfGeneric const &) = delete;
            MatchAllOfGeneric &
            operator=(MatchAllOfGeneric const &)
                = delete;
            constexpr MatchAllOfGeneric(MatchAllOfGeneric &&) = default;
            constexpr MatchAllOfGeneric &
            operator=(MatchAllOfGeneric &&) noexcept
                = default;

            constexpr MatchAllOfGeneric(
                MatcherTs const &...items CATCH_ATTR_LIFETIMEBOUND)
                : entries_{ { std::addressof(items)... } }
            {}

            constexpr explicit MatchAllOfGeneric(
                std::array<void const *, sizeof...(MatcherTs)> entries)
                : entries_(entries)
            {}

            [[nodiscard]] constexpr std::array<void const *,
                                               sizeof...(MatcherTs)> const &
            Entries() const noexcept
            {
                return entries_;
            }

            template <typename Arg>
            [[nodiscard]] constexpr bool
            match(Arg &&value) const
            {
                return EvaluateAllGeneric<MatcherTs...>(
                    value,
                    entries_,
                    std::index_sequence_for<MatcherTs...>{});
            }

            std::string
            describe() const override
            {
                return DescribeGenericComposite<MatcherTs...>(
                    " and ",
                    entries_,
                    std::index_sequence_for<MatcherTs...>{});
            }

            template <typename... RightTs>
            constexpr friend MatchAllOfGeneric<MatcherTs..., RightTs...>
            operator&&(MatchAllOfGeneric<MatcherTs...> &&left
                           CATCH_ATTR_LIFETIMEBOUND,
                       MatchAllOfGeneric<RightTs...> &&right
                           CATCH_ATTR_LIFETIMEBOUND)
            {
                return MatchAllOfGeneric<MatcherTs..., RightTs...>{
                    JoinPointers(left.Entries(), right.Entries())
                };
            }

            template <typename RightT>
            constexpr friend std::enable_if_t<
                is_matcher_v<RightT>,
                MatchAllOfGeneric<MatcherTs..., RightT>>
            operator&&(MatchAllOfGeneric<MatcherTs...> &&left
                           CATCH_ATTR_LIFETIMEBOUND,
                       RightT const &right CATCH_ATTR_LIFETIMEBOUND)
            {
                return MatchAllOfGeneric<MatcherTs..., RightT>{ AppendPointer(
                    left.Entries(),
                    static_cast<void const *>(std::addressof(right))) };
            }

            template <typename LeftT>
            constexpr friend std::enable_if_t<
                is_matcher_v<LeftT>,
                MatchAllOfGeneric<LeftT, MatcherTs...>>
            operator&&(LeftT const &left CATCH_ATTR_LIFETIMEBOUND,
                       MatchAllOfGeneric<MatcherTs...> &&right
                           CATCH_ATTR_LIFETIMEBOUND)
            {
                return MatchAllOfGeneric<LeftT, MatcherTs...>{ PrependPointer(
                    static_cast<void const *>(std::addressof(left)),
                    right.Entries()) };
            }
        };

        /// Flattened disjunction of generic (or mixed) matchers.
        template <typename... MatcherTs>
        class MatchAnyOfGeneric final: public MatcherGenericBase
        {
            std::array<void const *, sizeof...(MatcherTs)> entries_;

        public:
            MatchAnyOfGeneric(MatchAnyOfGeneric const &) = delete;
            MatchAnyOfGeneric &
            operator=(MatchAnyOfGeneric const &)
                = delete;
            constexpr MatchAnyOfGeneric(MatchAnyOfGeneric &&) = default;
            constexpr MatchAnyOfGeneric &
            operator=(MatchAnyOfGeneric &&) noexcept
                = default;

            constexpr MatchAnyOfGeneric(
                MatcherTs const &...items CATCH_ATTR_LIFETIMEBOUND)
                : entries_{ { std::addressof(items)... } }
            {}

            constexpr explicit MatchAnyOfGeneric(
                std::array<void const *, sizeof...(MatcherTs)> entries)
                : entries_(entries)
            {}

            [[nodiscard]] constexpr std::array<void const *,
                                               sizeof...(MatcherTs)> const &
            Entries() const noexcept
            {
                return entries_;
            }

            template <typename Arg>
            [[nodiscard]] constexpr bool
            match(Arg &&value) const
            {
                return EvaluateAnyGeneric<MatcherTs...>(
                    value,
                    entries_,
                    std::index_sequence_for<MatcherTs...>{});
            }

            std::string
            describe() const override
            {
                return DescribeGenericComposite<MatcherTs...>(
                    " or ",
                    entries_,
                    std::index_sequence_for<MatcherTs...>{});
            }

            template <typename... RightTs>
            constexpr friend MatchAnyOfGeneric<MatcherTs..., RightTs...>
            operator||(MatchAnyOfGeneric<MatcherTs...> &&left
                           CATCH_ATTR_LIFETIMEBOUND,
                       MatchAnyOfGeneric<RightTs...> &&right
                           CATCH_ATTR_LIFETIMEBOUND)
            {
                return MatchAnyOfGeneric<MatcherTs..., RightTs...>{
                    JoinPointers(left.Entries(), right.Entries())
                };
            }

            template <typename RightT>
            constexpr friend std::enable_if_t<
                is_matcher_v<RightT>,
                MatchAnyOfGeneric<MatcherTs..., RightT>>
            operator||(MatchAnyOfGeneric<MatcherTs...> &&left
                           CATCH_ATTR_LIFETIMEBOUND,
                       RightT const &right CATCH_ATTR_LIFETIMEBOUND)
            {
                return MatchAnyOfGeneric<MatcherTs..., RightT>{ AppendPointer(
                    left.Entries(),
                    static_cast<void const *>(std::addressof(right))) };
            }

            template <typename LeftT>
            constexpr friend std::enable_if_t<
                is_matcher_v<LeftT>,
                MatchAnyOfGeneric<LeftT, MatcherTs...>>
            operator||(LeftT const &left CATCH_ATTR_LIFETIMEBOUND,
                       MatchAnyOfGeneric<MatcherTs...> &&right
                           CATCH_ATTR_LIFETIMEBOUND)
            {
                return MatchAnyOfGeneric<LeftT, MatcherTs...>{ PrependPointer(
                    static_cast<void const *>(std::addressof(left)),
                    right.Entries()) };
            }
        };

        /// Negation of a generic matcher; double negation unwraps directly.
        template <typename MatcherT>
        class MatchNotOfGeneric final: public MatcherGenericBase
        {
            MatcherT const &inner_;

        public:
            MatchNotOfGeneric(MatchNotOfGeneric const &) = delete;
            MatchNotOfGeneric &
            operator=(MatchNotOfGeneric const &)
                = delete;
            constexpr MatchNotOfGeneric(MatchNotOfGeneric &&) = default;
            constexpr MatchNotOfGeneric &
            operator=(MatchNotOfGeneric &&) noexcept
                = default;

            constexpr explicit MatchNotOfGeneric(
                MatcherT const &inner CATCH_ATTR_LIFETIMEBOUND)
                : inner_(inner)
            {}

            template <typename Arg>
            [[nodiscard]] constexpr bool
            match(Arg &&value) const
            {
                return !inner_.match(value);
            }

            std::string
            describe() const override
            {
                return "not " + inner_.toString();
            }

            constexpr friend MatcherT const &
            operator!(MatchNotOfGeneric<MatcherT> const &negated
                          CATCH_ATTR_LIFETIMEBOUND)
            {
                return negated.inner_;
            }
        };
    } // namespace Detail

    // Composition of two generic matchers.
    template <typename LeftT, typename RightT>
    constexpr std::enable_if_t<Detail::are_generic_matchers_v<LeftT, RightT>,
                               Detail::MatchAllOfGeneric<LeftT, RightT>>
    operator&&(LeftT const &left CATCH_ATTR_LIFETIMEBOUND,
               RightT const &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return { left, right };
    }

    template <typename LeftT, typename RightT>
    constexpr std::enable_if_t<Detail::are_generic_matchers_v<LeftT, RightT>,
                               Detail::MatchAnyOfGeneric<LeftT, RightT>>
    operator||(LeftT const &left CATCH_ATTR_LIFETIMEBOUND,
               RightT const &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return { left, right };
    }

    template <typename MatcherT>
    constexpr std::enable_if_t<Detail::is_generic_matcher_v<MatcherT>,
                               Detail::MatchNotOfGeneric<MatcherT>>
    operator!(MatcherT const &inner CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::MatchNotOfGeneric<MatcherT>{ inner };
    }

    // Composition of a generic matcher with a typed matcher.
    template <typename LeftT, typename RightArg>
    std::enable_if_t<Detail::is_generic_matcher_v<LeftT>,
                     Detail::MatchAllOfGeneric<LeftT, MatcherBase<RightArg>>>
    operator&&(LeftT const &left CATCH_ATTR_LIFETIMEBOUND,
               MatcherBase<RightArg> const &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return { left, right };
    }

    template <typename LeftArg, typename RightT>
    std::enable_if_t<Detail::is_generic_matcher_v<RightT>,
                     Detail::MatchAllOfGeneric<MatcherBase<LeftArg>, RightT>>
    operator&&(MatcherBase<LeftArg> const &left CATCH_ATTR_LIFETIMEBOUND,
               RightT const &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return { left, right };
    }

    template <typename LeftT, typename RightArg>
    std::enable_if_t<Detail::is_generic_matcher_v<LeftT>,
                     Detail::MatchAnyOfGeneric<LeftT, MatcherBase<RightArg>>>
    operator||(LeftT const &left CATCH_ATTR_LIFETIMEBOUND,
               MatcherBase<RightArg> const &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return { left, right };
    }

    template <typename LeftArg, typename RightT>
    std::enable_if_t<Detail::is_generic_matcher_v<RightT>,
                     Detail::MatchAnyOfGeneric<MatcherBase<LeftArg>, RightT>>
    operator||(MatcherBase<LeftArg> const &left CATCH_ATTR_LIFETIMEBOUND,
               RightT const &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return { left, right };
    }
} // namespace Catch::Matchers
