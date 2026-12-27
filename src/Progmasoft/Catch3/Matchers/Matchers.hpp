// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Internal/CompilerCapabilities.hpp>
#include <Progmasoft/Catch3/Internal/LifetimeBound.hpp>
#include <Progmasoft/Catch3/Internal/TestMacroImpl.hpp>
#include <Progmasoft/Catch3/Matchers/Internal/Impl.hpp>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Catch::Matchers
{
    /// What every matcher has in common: it says what it checks.
    class MatcherUntypedBase
    {
    public:
        constexpr MatcherUntypedBase() = default;
        constexpr MatcherUntypedBase(const MatcherUntypedBase &) = default;
        constexpr MatcherUntypedBase(MatcherUntypedBase &&) = default;
        MatcherUntypedBase &
        operator=(const MatcherUntypedBase &) = delete;
        MatcherUntypedBase &
        operator=(MatcherUntypedBase &&) = delete;

        [[nodiscard]] std::string
        toString() const
        {
            return describe();
        }

    protected:
        CATCH_DESTRUCTOR_CONSTEXPR virtual ~MatcherUntypedBase() = default;

        virtual std::string
        describe() const;
    };

    /// A matcher of values of one type.
    template<typename T>
    class MatcherBase: public MatcherUntypedBase
    {
    public:
        virtual bool
        match(const T &value) const = 0;
    };

    namespace Detail
    {
        /// Whether a type is a matcher, whatever its reference and const.
        template<typename T>
        inline constexpr bool is_matcher_v
            = std::is_base_of_v<MatcherUntypedBase,
                                std::remove_cv_t<std::remove_reference_t<T>>>;

        /// Whether a matcher only refers to what it is made of, as what &&, ||
        /// and ! make does, and any that was given something with a name.
        template<typename Matcher>
        inline constexpr bool kBorrowsOperands = false;

        /// The same for a part of a matcher, which may itself be a reference.
        /// One to a function is safe, since functions are never gone.
        template<typename Part>
        inline constexpr bool kBorrows
            = (std::is_lvalue_reference_v<Part>
               && !std::is_function_v<std::remove_reference_t<Part>>)
              || kBorrowsOperands<std::remove_cv_t<Part>>;

        /// For `&&`: the word between the parts, and the answer of one part
        /// that settles the answer of all.
        struct Conjunction
        {
            static constexpr std::string_view kWord = " and ";
            static constexpr bool kDecider = false;
        };

        /// For `||`, as Conjunction is for `&&`.
        struct Disjunction
        {
            static constexpr std::string_view kWord = " or ";
            static constexpr bool kDecider = true;
        };

        /// Returns "( a and b )" for the descriptions of the parts of a chain.
        [[nodiscard]] std::string
        DescribeChain(const std::vector<std::string> &parts,
                      std::string_view word);

        /// Typed matchers joined by one operator. It refers to its parts and
        /// grows only while it is a temporary.
        template<typename T, typename Junction>
        class MatchChain final: public MatcherBase<T>
        {
        public:
            MatchChain() = default;
            MatchChain(const MatchChain &) = delete;
            MatchChain(MatchChain &&) = default;
            MatchChain &
            operator=(const MatchChain &) = delete;
            MatchChain &
            operator=(MatchChain &&) = delete;

            bool
            match(const T &value) const override
            {
                for (const MatcherBase<T> &part : parts_)
                {
                    if (part.match(value) == Junction::kDecider)
                    {
                        return Junction::kDecider;
                    }
                }
                return !Junction::kDecider;
            }

            [[nodiscard]] MatchChain
            Append(const MatcherBase<T> &part) &&
            {
                parts_.emplace_back(part);
                return std::move(*this);
            }

            [[nodiscard]] MatchChain
            Prepend(const MatcherBase<T> &part) &&
            {
                parts_.emplace(parts_.begin(), part);
                return std::move(*this);
            }

            [[nodiscard]] MatchChain
            Splice(MatchChain &&other) &&
            {
                parts_.insert(parts_.end(),
                              other.parts_.begin(),
                              other.parts_.end());
                return std::move(*this);
            }

        private:
            std::string
            describe() const override
            {
                std::vector<std::string> descriptions;
                descriptions.reserve(parts_.size());
                for (const MatcherBase<T> &part : parts_)
                {
                    descriptions.push_back(part.toString());
                }
                return DescribeChain(descriptions, Junction::kWord);
            }

            std::vector<std::reference_wrapper<const MatcherBase<T>>> parts_;
        };

        template<typename T>
        using MatchAllOf = MatchChain<T, Conjunction>;
        template<typename T>
        using MatchAnyOf = MatchChain<T, Disjunction>;

        /// The opposite of a typed matcher, which it refers to.
        template<typename T>
        class MatchNotOf final: public MatcherBase<T>
        {
        public:
            explicit MatchNotOf(
                const MatcherBase<T> &negated CATCH_ATTR_LIFETIMEBOUND)
                : negated_(negated)
            {}

            bool
            match(const T &value) const override
            {
                return !negated_.match(value);
            }

        private:
            std::string
            describe() const override
            {
                return "not " + negated_.toString();
            }

            const MatcherBase<T> &negated_;
        };

        template<typename T, typename Junction>
        inline constexpr bool kBorrowsOperands<MatchChain<T, Junction>> = true;
        template<typename T>
        inline constexpr bool kBorrowsOperands<MatchNotOf<T>> = true;
    } // namespace Detail

    // A stored chain must not grow, hence the deleted overloads.

    template<typename T>
    [[nodiscard]] Detail::MatchAllOf<T>
    operator&&(const MatcherBase<T> &left CATCH_ATTR_LIFETIMEBOUND,
               const MatcherBase<T> &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::MatchAllOf<T>{}.Append(left).Append(right);
    }

    template<typename T>
    [[nodiscard]] Detail::MatchAllOf<T>
    operator&&(Detail::MatchAllOf<T> &&chain,
               const MatcherBase<T> &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return std::move(chain).Append(right);
    }

    template<typename T>
    [[nodiscard]] Detail::MatchAllOf<T>
    operator&&(const MatcherBase<T> &left CATCH_ATTR_LIFETIMEBOUND,
               Detail::MatchAllOf<T> &&chain)
    {
        return std::move(chain).Prepend(left);
    }

    template<typename T>
    [[nodiscard]] Detail::MatchAllOf<T>
    operator&&(Detail::MatchAllOf<T> &&left, Detail::MatchAllOf<T> &&right)
    {
        return std::move(left).Splice(std::move(right));
    }

    template<typename T>
    void
    operator&&(const Detail::MatchAllOf<T> &, const MatcherBase<T> &) = delete;
    template<typename T>
    void
    operator&&(const MatcherBase<T> &, const Detail::MatchAllOf<T> &) = delete;

    template<typename T>
    [[nodiscard]] Detail::MatchAnyOf<T>
    operator||(const MatcherBase<T> &left CATCH_ATTR_LIFETIMEBOUND,
               const MatcherBase<T> &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::MatchAnyOf<T>{}.Append(left).Append(right);
    }

    template<typename T>
    [[nodiscard]] Detail::MatchAnyOf<T>
    operator||(Detail::MatchAnyOf<T> &&chain,
               const MatcherBase<T> &right CATCH_ATTR_LIFETIMEBOUND)
    {
        return std::move(chain).Append(right);
    }

    template<typename T>
    [[nodiscard]] Detail::MatchAnyOf<T>
    operator||(const MatcherBase<T> &left CATCH_ATTR_LIFETIMEBOUND,
               Detail::MatchAnyOf<T> &&chain)
    {
        return std::move(chain).Prepend(left);
    }

    template<typename T>
    [[nodiscard]] Detail::MatchAnyOf<T>
    operator||(Detail::MatchAnyOf<T> &&left, Detail::MatchAnyOf<T> &&right)
    {
        return std::move(left).Splice(std::move(right));
    }

    template<typename T>
    void
    operator||(const Detail::MatchAnyOf<T> &, const MatcherBase<T> &) = delete;
    template<typename T>
    void
    operator||(const MatcherBase<T> &, const Detail::MatchAnyOf<T> &) = delete;

    template<typename T>
    [[nodiscard]] Detail::MatchNotOf<T>
    operator!(const MatcherBase<T> &negated CATCH_ATTR_LIFETIMEBOUND)
    {
        return Detail::MatchNotOf<T>{ negated };
    }
} // namespace Catch::Matchers

// clang-format off
#if !defined(CATCH_CONFIG_DISABLE)

#    if !defined(CATCH_CONFIG_THREAD_SAFE_ASSERTIONS) && !defined(CATCH_CONFIG_FAST_COMPILE) && !defined(CATCH_CONFIG_DISABLE_EXCEPTIONS)
#        define INTERNAL_CATCH_THAT(macroName, disposition, value, matcher)                                     \
            do                                                                                                  \
            {                                                                                                   \
                const bool catchAssertionFast = Catch::Detail::enterFastAssertion(                              \
                    macroName##_catch_sr, CATCH_INTERNAL_LINEINFO,                                              \
                    CATCH_INTERNAL_STRINGIFY(value) ", " CATCH_INTERNAL_STRINGIFY(matcher),                     \
                    disposition);                                                                               \
                std::uint8_t catchAssertionReaction = 0;                                                        \
                try                                                                                             \
                {                                                                                               \
                    catchAssertionReaction = Catch::Detail::handleFastOrSlowExpr(                               \
                        catchAssertionFast, macroName##_catch_sr, CATCH_INTERNAL_LINEINFO,                      \
                        CATCH_INTERNAL_STRINGIFY(value) ", " CATCH_INTERNAL_STRINGIFY(matcher),                 \
                        disposition, Catch::Matchers::Detail::Judge(value, matcher));                           \
                }                                                                                               \
                catch (...)                                                                                     \
                {                                                                                               \
                    catchAssertionReaction = Catch::Detail::finishSlowAssertionException(                       \
                        macroName##_catch_sr, CATCH_INTERNAL_LINEINFO,                                          \
                        CATCH_INTERNAL_STRINGIFY(value) ", " CATCH_INTERNAL_STRINGIFY(matcher),                 \
                        disposition);                                                                           \
                }                                                                                               \
                if (CATCH_INTERNAL_UNLIKELY(catchAssertionReaction != 0))                                       \
                {                                                                                               \
                    Catch::Detail::applySlowReaction(catchAssertionReaction);                                   \
                }                                                                                               \
            } while (false)
#    else
#        define INTERNAL_CATCH_THAT(macroName, disposition, value, matcher)                           \
            do                                                                                        \
            {                                                                                         \
                Catch::AssertionHandler catchAssertionHandler(                                        \
                    macroName##_catch_sr, CATCH_INTERNAL_LINEINFO,                                    \
                    CATCH_INTERNAL_STRINGIFY(value) ", " CATCH_INTERNAL_STRINGIFY(matcher),           \
                    disposition);                                                                     \
                INTERNAL_CATCH_TRY                                                                    \
                {                                                                                     \
                    catchAssertionHandler.handleExpr(Catch::Matchers::Detail::Judge(value, matcher)); \
                }                                                                                     \
                INTERNAL_CATCH_CATCH(catchAssertionHandler)                                           \
                catchAssertionHandler.complete();                                                     \
            } while (false)
#    endif

#    define INTERNAL_CATCH_THROWS_MATCHES(macroName, disposition, expression, type, matcher)           \
        do                                                                                             \
        {                                                                                              \
            Catch::AssertionHandler catchAssertionHandler(                                             \
                macroName##_catch_sr, CATCH_INTERNAL_LINEINFO,                                         \
                CATCH_INTERNAL_STRINGIFY(expression) ", " CATCH_INTERNAL_STRINGIFY(type) ", "          \
                CATCH_INTERNAL_STRINGIFY(matcher),                                                     \
                disposition);                                                                          \
            if (catchAssertionHandler.allowThrows())                                                   \
                try                                                                                    \
                {                                                                                      \
                    CATCH_INTERNAL_START_WARNINGS_SUPPRESSION                                          \
                    CATCH_INTERNAL_SUPPRESS_UNUSED_RESULT                                              \
                    CATCH_INTERNAL_SUPPRESS_USELESS_CAST_WARNINGS                                      \
                    static_cast<void>(expression);                                                     \
                    CATCH_INTERNAL_STOP_WARNINGS_SUPPRESSION                                           \
                    catchAssertionHandler.handleUnexpectedExceptionNotThrown();                        \
                }                                                                                      \
                catch (const type &caught)                                                             \
                {                                                                                      \
                    catchAssertionHandler.handleExpr(Catch::Matchers::Detail::Judge(caught, matcher)); \
                }                                                                                      \
                catch (...)                                                                            \
                {                                                                                      \
                    catchAssertionHandler.handleUnexpectedInflightException();                         \
                }                                                                                      \
            else                                                                                       \
                catchAssertionHandler.handleThrowingCallSkipped();                                     \
            catchAssertionHandler.complete();                                                          \
        } while (false)

// The message is the call as the source writes it.
#    define INTERNAL_CATCH_STATIC_THAT(succeed, value, matcher, text) \
        do                                                            \
        {                                                             \
            static_assert((matcher).match(value), text);              \
            succeed(text);                                            \
        } while (false)

#endif

#if defined(CATCH_CONFIG_PREFIX_ALL) && !defined(CATCH_CONFIG_DISABLE)

#    define CATCH_CHECK_THAT(value, matcher) \
        INTERNAL_CATCH_THAT("CATCH_CHECK_THAT", Catch::ResultDisposition::ContinueOnFailure, value, matcher)
#    define CATCH_CHECK_THROWS_WITH(expression, matcher) \
        INTERNAL_CATCH_THROWS_STR_MATCHES("CATCH_CHECK_THROWS_WITH", Catch::ResultDisposition::ContinueOnFailure, matcher, expression)
#    define CATCH_CHECK_THROWS_MATCHES(expression, type, matcher) \
        INTERNAL_CATCH_THROWS_MATCHES("CATCH_CHECK_THROWS_MATCHES", Catch::ResultDisposition::ContinueOnFailure, expression, type, matcher)
#    define CATCH_REQUIRE_THAT(value, matcher) \
        INTERNAL_CATCH_THAT("CATCH_REQUIRE_THAT", Catch::ResultDisposition::Normal, value, matcher)
#    define CATCH_REQUIRE_THROWS_WITH(expression, matcher) \
        INTERNAL_CATCH_THROWS_STR_MATCHES("CATCH_REQUIRE_THROWS_WITH", Catch::ResultDisposition::Normal, matcher, expression)
#    define CATCH_REQUIRE_THROWS_MATCHES(expression, type, matcher) \
        INTERNAL_CATCH_THROWS_MATCHES("CATCH_REQUIRE_THROWS_MATCHES", Catch::ResultDisposition::Normal, expression, type, matcher)

#    if !defined(CATCH_CONFIG_RUNTIME_STATIC_REQUIRE)
#        define CATCH_STATIC_CHECK_THAT(value, matcher) \
            INTERNAL_CATCH_STATIC_THAT(CATCH_SUCCEED, value, matcher, #matcher ".match( " #value " )")
#        define CATCH_STATIC_REQUIRE_THAT(value, matcher) \
            INTERNAL_CATCH_STATIC_THAT(CATCH_SUCCEED, value, matcher, #matcher ".match( " #value " )")
#    else
#        define CATCH_STATIC_CHECK_THAT(value, matcher) \
            CATCH_CHECK_THAT(value, matcher)
#        define CATCH_STATIC_REQUIRE_THAT(value, matcher) \
            CATCH_REQUIRE_THAT(value, matcher)
#    endif

#elif defined(CATCH_CONFIG_PREFIX_ALL) && defined(CATCH_CONFIG_DISABLE)

#    define CATCH_CHECK_THAT(...) (void)(0)
#    define CATCH_REQUIRE_THAT(...) (void)(0)
#    define CATCH_CHECK_THROWS_WITH(...) (void)(0)
#    define CATCH_REQUIRE_THROWS_WITH(...) (void)(0)
#    define CATCH_CHECK_THROWS_MATCHES(...) (void)(0)
#    define CATCH_REQUIRE_THROWS_MATCHES(...) (void)(0)
#    define CATCH_STATIC_CHECK_THAT(...) (void)(0)
#    define CATCH_STATIC_REQUIRE_THAT(...) (void)(0)

#elif !defined(CATCH_CONFIG_PREFIX_ALL) && !defined(CATCH_CONFIG_DISABLE)

#    define CHECK_THAT(value, matcher) \
        INTERNAL_CATCH_THAT("CHECK_THAT", Catch::ResultDisposition::ContinueOnFailure, value, matcher)
#    define CHECK_THROWS_WITH(expression, matcher) \
        INTERNAL_CATCH_THROWS_STR_MATCHES("CHECK_THROWS_WITH", Catch::ResultDisposition::ContinueOnFailure, matcher, expression)
#    define CHECK_THROWS_MATCHES(expression, type, matcher) \
        INTERNAL_CATCH_THROWS_MATCHES("CHECK_THROWS_MATCHES", Catch::ResultDisposition::ContinueOnFailure, expression, type, matcher)
#    define REQUIRE_THAT(value, matcher) \
        INTERNAL_CATCH_THAT("REQUIRE_THAT", Catch::ResultDisposition::Normal, value, matcher)
#    define REQUIRE_THROWS_WITH(expression, matcher) \
        INTERNAL_CATCH_THROWS_STR_MATCHES("REQUIRE_THROWS_WITH", Catch::ResultDisposition::Normal, matcher, expression)
#    define REQUIRE_THROWS_MATCHES(expression, type, matcher) \
        INTERNAL_CATCH_THROWS_MATCHES("REQUIRE_THROWS_MATCHES", Catch::ResultDisposition::Normal, expression, type, matcher)

#    if !defined(CATCH_CONFIG_RUNTIME_STATIC_REQUIRE)
#        define STATIC_CHECK_THAT(value, matcher) \
            INTERNAL_CATCH_STATIC_THAT(SUCCEED, value, matcher, #matcher ".match( " #value " )")
#        define STATIC_REQUIRE_THAT(value, matcher) \
            INTERNAL_CATCH_STATIC_THAT(SUCCEED, value, matcher, #matcher ".match( " #value " )")
#    else
#        define STATIC_CHECK_THAT(value, matcher) \
            CHECK_THAT(value, matcher)
#        define STATIC_REQUIRE_THAT(value, matcher) \
            REQUIRE_THAT(value, matcher)
#    endif

#elif !defined(CATCH_CONFIG_PREFIX_ALL) && defined(CATCH_CONFIG_DISABLE)

#    define CHECK_THAT(...) (void)(0)
#    define REQUIRE_THAT(...) (void)(0)
#    define CHECK_THROWS_WITH(...) (void)(0)
#    define REQUIRE_THROWS_WITH(...) (void)(0)
#    define CHECK_THROWS_MATCHES(...) (void)(0)
#    define REQUIRE_THROWS_MATCHES(...) (void)(0)
#    define STATIC_CHECK_THAT(...) (void)(0)
#    define STATIC_REQUIRE_THAT(...) (void)(0)

#endif
// clang-format on
