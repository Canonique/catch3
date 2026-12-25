// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Internal/LifetimeBound.hpp>
#include <Progmasoft/Catch3/Matchers/Internal/Impl.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Catch::Matchers
{
    /// Base class for all typed and generic Catch3 matchers.
    class MatcherUntypedBase
    {
    public:
        constexpr MatcherUntypedBase() = default;
        constexpr MatcherUntypedBase(MatcherUntypedBase const &) = default;
        constexpr MatcherUntypedBase(MatcherUntypedBase &&) = default;

        MatcherUntypedBase &
        operator=(MatcherUntypedBase const &)
            = delete;
        MatcherUntypedBase &
        operator=(MatcherUntypedBase &&)
            = delete;

        [[nodiscard]] std::string
        toString() const;

    protected:
        CATCH_DESTRUCTOR_CONSTEXPR virtual ~MatcherUntypedBase() = default;

        /// Returns a human-readable description of the matcher condition.
        [[nodiscard]] virtual std::string
        describe() const;
    };

    /// Typed matcher interface for matching values of type `T`.
    template <typename T>
    class MatcherBase: public MatcherUntypedBase
    {
    public:
        [[nodiscard]] virtual bool
        match(T const &value) const
            = 0;
    };

    namespace Detail
    {
        /// Formats a sequence of matcher descriptions as `( a <sep> b )`.
        [[nodiscard]] std::string
        FormatJoinedDescriptions(std::string_view separator,
                                 std::string const *first,
                                 std::string const *last);

        template <typename ArgT>
        [[nodiscard]] std::string
        DescribeTypedComposite(std::string_view separator,
                               std::vector<MatcherBase<ArgT> const *> const &items)
        {
            std::vector<std::string> rendered;
            rendered.reserve(items.size());
            for (const auto *item : items)
            {
                rendered.push_back(item->toString());
            }
            return FormatJoinedDescriptions(separator,
                                            rendered.data(),
                                            rendered.data() + rendered.size());
        }

        /// Conjunction of typed `MatcherBase<ArgT>` references.
        template <typename ArgT>
        class MatchAllOf final: public MatcherBase<ArgT>
        {
            std::vector<MatcherBase<ArgT> const *> parts_;

        public:
            MatchAllOf() = default;
            MatchAllOf(MatchAllOf const &) = delete;
            MatchAllOf &
            operator=(MatchAllOf const &)
                = delete;
            MatchAllOf(MatchAllOf &&) = default;
            MatchAllOf &
            operator=(MatchAllOf &&)
                = default;

            bool
            match(ArgT const &value) const override
            {
                return std::all_of(parts_.begin(),
                                   parts_.end(),
                                   [&value](MatcherBase<ArgT> const *item) {
                                       return item->match(value);
                                   });
            }

            std::string
            describe() const override
            {
                return DescribeTypedComposite(" and ", parts_);
            }

            friend MatchAllOf
            operator&&(MatchAllOf &&left,
                       MatcherBase<ArgT> const &right CATCH_ATTR_LIFETIMEBOUND)
            {
                left.parts_.push_back(&right);
                return std::move(left);
            }

            friend MatchAllOf
            operator&&(MatcherBase<ArgT> const &left CATCH_ATTR_LIFETIMEBOUND,
                       MatchAllOf &&right)
            {
                right.parts_.insert(right.parts_.begin(), &left);
                return std::move(right);
            }
        };

        template <typename ArgT>
        MatchAllOf<ArgT>
        operator&&(MatchAllOf<ArgT> const &, MatcherBase<ArgT> const &)
            = delete;

        template <typename ArgT>
        MatchAllOf<ArgT>
        operator&&(MatcherBase<ArgT> const &, MatchAllOf<ArgT> const &)
            = delete;

        /// Disjunction of typed `MatcherBase<ArgT>` references.
        template <typename ArgT>
        class MatchAnyOf final: public MatcherBase<ArgT>
        {
            std::vector<MatcherBase<ArgT> const *> parts_;

        public:
            MatchAnyOf() = default;
            MatchAnyOf(MatchAnyOf const &) = delete;
            MatchAnyOf &
            operator=(MatchAnyOf const &)
                = delete;
            MatchAnyOf(MatchAnyOf &&) = default;
            MatchAnyOf &
            operator=(MatchAnyOf &&)
                = default;

            bool
            match(ArgT const &value) const override
            {
                return std::any_of(parts_.begin(),
                                   parts_.end(),
                                   [&value](MatcherBase<ArgT> const *item) {
                                       return item->match(value);
                                   });
            }

            std::string
            describe() const override
            {
                return DescribeTypedComposite(" or ", parts_);
            }

            friend MatchAnyOf
            operator||(MatchAnyOf &&left,
                       MatcherBase<ArgT> const &right CATCH_ATTR_LIFETIMEBOUND)
            {
                left.parts_.push_back(&right);
                return std::move(left);
            }

            friend MatchAnyOf
            operator||(MatcherBase<ArgT> const &left CATCH_ATTR_LIFETIMEBOUND,
                       MatchAnyOf &&right)
            {
                right.parts_.insert(right.parts_.begin(), &left);
                return std::move(right);
            }
        };

        template <typename ArgT>
        MatchAnyOf<ArgT>
        operator||(MatchAnyOf<ArgT> const &, MatcherBase<ArgT> const &)
            = delete;

        template <typename ArgT>
        MatchAnyOf<ArgT>
        operator||(MatcherBase<ArgT> const &, MatchAnyOf<ArgT> const &)
            = delete;

        /// Negation of a typed `MatcherBase<ArgT>` reference.
        template <typename ArgT>
        class MatchNotOf final: public MatcherBase<ArgT>
        {
            MatcherBase<ArgT> const &inner_;

        public:
            explicit MatchNotOf(
                MatcherBase<ArgT> const &inner CATCH_ATTR_LIFETIMEBOUND)
                : inner_(inner)
            {}

            bool
            match(ArgT const &value) const override
            {
                return !inner_.match(value);
            }

            std::string
            describe() const override
            {
                return "not " + inner_.toString();
            }
        };
    } // namespace Detail

    template <typename T>
    Detail::MatchAllOf<T>
    operator&&(MatcherBase<T> const &left CATCH_ATTR_LIFETIMEBOUND,
               MatcherBase<T> const &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::MatchAllOf<T>{} && left && right;
    }

    template <typename T>
    Detail::MatchAnyOf<T>
    operator||(MatcherBase<T> const &left CATCH_ATTR_LIFETIMEBOUND,
               MatcherBase<T> const &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::MatchAnyOf<T>{} || left || right;
    }

    template <typename T>
    Detail::MatchNotOf<T>
    operator!(MatcherBase<T> const &inner CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::MatchNotOf<T>{ inner };
    }
} // namespace Catch::Matchers

#if defined(CATCH_CONFIG_DISABLE)
#    if defined(CATCH_CONFIG_PREFIX_ALL)
#        define CATCH_CHECK_THAT(arg, matcher) static_cast<void>(0)
#        define CATCH_REQUIRE_THAT(arg, matcher) static_cast<void>(0)
#        define CATCH_STATIC_CHECK_THAT(arg, matcher) static_cast<void>(0)
#        define CATCH_STATIC_REQUIRE_THAT(arg, matcher) static_cast<void>(0)
#        define CATCH_CHECK_THROWS_WITH(expr, matcher) static_cast<void>(0)
#        define CATCH_REQUIRE_THROWS_WITH(expr, matcher) static_cast<void>(0)
#        define CATCH_CHECK_THROWS_MATCHES(expr, exceptionType, matcher)       \
            static_cast<void>(0)
#        define CATCH_REQUIRE_THROWS_MATCHES(expr, exceptionType, matcher)     \
            static_cast<void>(0)
#    else
#        define CHECK_THAT(arg, matcher) static_cast<void>(0)
#        define REQUIRE_THAT(arg, matcher) static_cast<void>(0)
#        define STATIC_CHECK_THAT(arg, matcher) static_cast<void>(0)
#        define STATIC_REQUIRE_THAT(arg, matcher) static_cast<void>(0)
#        define CHECK_THROWS_WITH(expr, matcher) static_cast<void>(0)
#        define REQUIRE_THROWS_WITH(expr, matcher) static_cast<void>(0)
#        define CHECK_THROWS_MATCHES(expr, exceptionType, matcher)             \
            static_cast<void>(0)
#        define REQUIRE_THROWS_MATCHES(expr, exceptionType, matcher)           \
            static_cast<void>(0)
#    endif
#elif defined(CATCH_CONFIG_PREFIX_ALL)
#    define CATCH_CHECK_THAT(arg, matcher)                                     \
        INTERNAL_CHECK_THAT("CATCH_CHECK_THAT",                                \
                            matcher,                                           \
                            Catch::ResultDisposition::ContinueOnFailure,       \
                            arg)
#    define CATCH_REQUIRE_THAT(arg, matcher)                                   \
        INTERNAL_CHECK_THAT("CATCH_REQUIRE_THAT",                              \
                            matcher,                                           \
                            Catch::ResultDisposition::Normal,                  \
                            arg)
#    define CATCH_CHECK_THROWS_WITH(expr, matcher)                             \
        INTERNAL_CATCH_THROWS_STR_MATCHES(                                     \
            "CATCH_CHECK_THROWS_WITH",                                         \
            Catch::ResultDisposition::ContinueOnFailure,                       \
            matcher,                                                           \
            expr)
#    define CATCH_REQUIRE_THROWS_WITH(expr, matcher)                           \
        INTERNAL_CATCH_THROWS_STR_MATCHES("CATCH_REQUIRE_THROWS_WITH",         \
                                          Catch::ResultDisposition::Normal,    \
                                          matcher,                             \
                                          expr)
#    define CATCH_CHECK_THROWS_MATCHES(expr, exceptionType, matcher)           \
        INTERNAL_CATCH_THROWS_MATCHES(                                         \
            "CATCH_CHECK_THROWS_MATCHES",                                      \
            exceptionType,                                                     \
            Catch::ResultDisposition::ContinueOnFailure,                       \
            matcher,                                                           \
            expr)
#    define CATCH_REQUIRE_THROWS_MATCHES(expr, exceptionType, matcher)         \
        INTERNAL_CATCH_THROWS_MATCHES("CATCH_REQUIRE_THROWS_MATCHES",          \
                                      exceptionType,                           \
                                      Catch::ResultDisposition::Normal,        \
                                      matcher,                                 \
                                      expr)
#    if defined(CATCH_CONFIG_RUNTIME_STATIC_REQUIRE)
#        define CATCH_STATIC_CHECK_THAT(arg, matcher)                          \
            CATCH_CHECK_THAT(arg, matcher)
#        define CATCH_STATIC_REQUIRE_THAT(arg, matcher)                        \
            CATCH_REQUIRE_THAT(arg, matcher)
#    else
#        define CATCH_STATIC_CHECK_THAT(arg, matcher)                          \
            static_assert((matcher).match(arg), #matcher ".match( " #arg " )"); \
            CATCH_SUCCEED(#matcher ".match( " #arg " )")
#        define CATCH_STATIC_REQUIRE_THAT(arg, matcher)                        \
            static_assert((matcher).match(arg), #matcher ".match( " #arg " )"); \
            CATCH_SUCCEED(#matcher ".match( " #arg " )")
#    endif
#else
#    define CHECK_THAT(arg, matcher)                                           \
        INTERNAL_CHECK_THAT("CHECK_THAT",                                      \
                            matcher,                                           \
                            Catch::ResultDisposition::ContinueOnFailure,       \
                            arg)
#    define REQUIRE_THAT(arg, matcher)                                         \
        INTERNAL_CHECK_THAT("REQUIRE_THAT",                                    \
                            matcher,                                           \
                            Catch::ResultDisposition::Normal,                  \
                            arg)
#    define CHECK_THROWS_WITH(expr, matcher)                                   \
        INTERNAL_CATCH_THROWS_STR_MATCHES(                                     \
            "CHECK_THROWS_WITH",                                               \
            Catch::ResultDisposition::ContinueOnFailure,                       \
            matcher,                                                           \
            expr)
#    define REQUIRE_THROWS_WITH(expr, matcher)                                 \
        INTERNAL_CATCH_THROWS_STR_MATCHES("REQUIRE_THROWS_WITH",               \
                                          Catch::ResultDisposition::Normal,    \
                                          matcher,                             \
                                          expr)
#    define CHECK_THROWS_MATCHES(expr, exceptionType, matcher)                 \
        INTERNAL_CATCH_THROWS_MATCHES(                                         \
            "CHECK_THROWS_MATCHES",                                            \
            exceptionType,                                                     \
            Catch::ResultDisposition::ContinueOnFailure,                       \
            matcher,                                                           \
            expr)
#    define REQUIRE_THROWS_MATCHES(expr, exceptionType, matcher)               \
        INTERNAL_CATCH_THROWS_MATCHES("REQUIRE_THROWS_MATCHES",                \
                                      exceptionType,                           \
                                      Catch::ResultDisposition::Normal,        \
                                      matcher,                                 \
                                      expr)
#    if defined(CATCH_CONFIG_RUNTIME_STATIC_REQUIRE)
#        define STATIC_CHECK_THAT(arg, matcher) CHECK_THAT(arg, matcher)
#        define STATIC_REQUIRE_THAT(arg, matcher) REQUIRE_THAT(arg, matcher)
#    else
#        define STATIC_CHECK_THAT(arg, matcher)                                \
            static_assert((matcher).match(arg), #matcher ".match( " #arg " )"); \
            SUCCEED(#matcher ".match( " #arg " )")
#        define STATIC_REQUIRE_THAT(arg, matcher)                              \
            static_assert((matcher).match(arg), #matcher ".match( " #arg " )"); \
            SUCCEED(#matcher ".match( " #arg " )")
#    endif
#endif
