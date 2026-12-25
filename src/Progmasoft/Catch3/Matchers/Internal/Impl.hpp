// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Internal/AssertionHandler.hpp>
#include <Progmasoft/Catch3/Internal/Decomposer.hpp>
#include <Progmasoft/Catch3/Internal/PreprocessorInternalStringify.hpp>
#include <Progmasoft/Catch3/Internal/SourceLineInfo.hpp>

#include <ostream>
#include <string>
#include <utility>

namespace Catch
{
    namespace Matchers
    {
        template <typename T>
        class MatcherBase;
    } // namespace Matchers

    using StringMatcher = Matchers::MatcherBase<std::string>;

    void
    handleExceptionMatchExpr(AssertionHandler &handler,
                             StringMatcher const &matcher);

#if defined(__clang__)
#    pragma clang diagnostic push
#    pragma clang diagnostic ignored "-Wsign-compare"
#    pragma clang diagnostic ignored "-Wnon-virtual-dtor"
#elif defined(__GNUC__)
#    pragma GCC diagnostic push
#    pragma GCC diagnostic ignored "-Wsign-compare"
#    pragma GCC diagnostic ignored "-Wnon-virtual-dtor"
#endif

    /// Transient expression binding a tested value to a matcher instance.
    template <typename ArgT, typename MatcherT>
    class MatchExpr final: public ITransientExpression
    {
        ArgT &&argument_;
        MatcherT const &matcher_;

        static void
        WriteExpression(void const *rawSelf, std::ostream &out)
        {
            const auto *base
                = static_cast<ITransientExpression const *>(rawSelf);
            const auto &self = *static_cast<MatchExpr const *>(base);
            out << Catch::Detail::stringify(self.argument_) << ' '
                << self.matcher_.toString();
        }

    public:
        constexpr MatchExpr(ArgT &&argument, MatcherT const &matcher)
            : ITransientExpression{ &WriteExpression,
                                    true,
                                    matcher.match(argument) }
            , argument_(std::forward<ArgT>(argument))
            , matcher_(matcher)
        {}
    };

#if defined(__clang__)
#    pragma clang diagnostic pop
#elif defined(__GNUC__)
#    pragma GCC diagnostic pop
#endif

    template <typename ArgT, typename MatcherT>
    constexpr MatchExpr<ArgT, MatcherT>
    makeMatchExpr(ArgT &&argument, MatcherT const &matcher)
    {
        return MatchExpr<ArgT, MatcherT>(std::forward<ArgT>(argument), matcher);
    }
} // namespace Catch

#define INTERNAL_CHECK_THAT(macroName, matcher, disposition, argument)         \
    do                                                                         \
    {                                                                          \
        Catch::AssertionHandler catchAssertionHandler(                         \
            macroName##_catch_sr,                                              \
            CATCH_INTERNAL_LINEINFO,                                           \
            CATCH_INTERNAL_STRINGIFY(argument) ", "                            \
                CATCH_INTERNAL_STRINGIFY(matcher),                             \
            disposition);                                                      \
        INTERNAL_CATCH_TRY                                                     \
        {                                                                      \
            catchAssertionHandler.handleExpr(                                  \
                Catch::makeMatchExpr(argument, matcher));                      \
        }                                                                      \
        INTERNAL_CATCH_CATCH(catchAssertionHandler)                            \
        catchAssertionHandler.complete();                                      \
    } while (false)

#define INTERNAL_CATCH_THROWS_MATCHES(                                         \
    macroName, exceptionType, disposition, matcher, ...)                       \
    do                                                                         \
    {                                                                          \
        Catch::AssertionHandler catchAssertionHandler(                         \
            macroName##_catch_sr,                                              \
            CATCH_INTERNAL_LINEINFO,                                           \
            CATCH_INTERNAL_STRINGIFY(__VA_ARGS__) ", "                         \
                CATCH_INTERNAL_STRINGIFY(exceptionType) ", "                   \
                CATCH_INTERNAL_STRINGIFY(matcher),                             \
            disposition);                                                      \
        if (!catchAssertionHandler.allowThrows())                              \
        {                                                                      \
            catchAssertionHandler.handleThrowingCallSkipped();                 \
        }                                                                      \
        else                                                                   \
        {                                                                      \
            try                                                                \
            {                                                                  \
                CATCH_INTERNAL_START_WARNINGS_SUPPRESSION                      \
                CATCH_INTERNAL_SUPPRESS_USELESS_CAST_WARNINGS                  \
                static_cast<void>(__VA_ARGS__);                                \
                CATCH_INTERNAL_STOP_WARNINGS_SUPPRESSION                       \
                catchAssertionHandler.handleUnexpectedExceptionNotThrown();    \
            }                                                                  \
            catch (exceptionType const &caughtException)                       \
            {                                                                  \
                catchAssertionHandler.handleExpr(                              \
                    Catch::makeMatchExpr(caughtException, matcher));           \
            }                                                                  \
            catch (...)                                                        \
            {                                                                  \
                catchAssertionHandler.handleUnexpectedInflightException();     \
            }                                                                  \
        }                                                                      \
        catchAssertionHandler.complete();                                      \
    } while (false)
