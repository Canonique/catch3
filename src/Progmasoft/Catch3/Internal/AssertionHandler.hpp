
//              Copyright Catch2 Authors
// Distributed under the Boost Software License, Version 1.0.
//   (See accompanying file LICENSE.txt or copy at
//        https://www.boost.org/LICENSE_1_0.txt)

// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <Progmasoft/Catch3/AssertionInfo.hpp>
#include <Progmasoft/Catch3/Internal/Decomposer.hpp>
#include <Progmasoft/Catch3/UserConfig.hpp>

#include <cstdint>
#include <string>

#if defined( __GNUC__ ) || defined( __clang__ )
#    define CATCH_INTERNAL_LIKELY( expr ) __builtin_expect( !!( expr ), 1 )
#    define CATCH_INTERNAL_UNLIKELY( expr ) __builtin_expect( !!( expr ), 0 )
#    define CATCH_INTERNAL_COLD __attribute__( ( cold ) )
#else
#    define CATCH_INTERNAL_LIKELY( expr ) ( expr )
#    define CATCH_INTERNAL_UNLIKELY( expr ) ( expr )
#    define CATCH_INTERNAL_COLD
#endif

namespace Catch {

    class RunContext;

    namespace Detail {
        struct FastAssertionState {
            bool enabled = false;
            bool lastPassed = false;
            bool clearMessageScopes = false;
            std::uint64_t passedCount = 0;
            SourceLineInfo lastKnownLineInfo{ "DummyLocation",
                                              static_cast<std::size_t>( -1 ) };
        };

#if !defined( CATCH_CONFIG_THREAD_SAFE_ASSERTIONS )
        extern FastAssertionState g_fastAssertionState;

        CATCH_INTERNAL_COLD void notifySlowAssertionStart(
            AssertionInfo const& info );

        CATCH_INTERNAL_COLD std::uint8_t finishSlowAssertion(
            AssertionInfo const& info,
            ITransientExpression const& expr );

        template <typename T>
        CATCH_INTERNAL_COLD std::uint8_t finishSlowAssertion(
            AssertionInfo const& info,
            ExprLhs<T> const& expr ) {
            return finishSlowAssertion( info, expr.makeUnaryExpr() );
        }

        CATCH_INTERNAL_COLD std::uint8_t finishSlowAssertionException(
            AssertionInfo const& info ) noexcept;

        CATCH_INTERNAL_COLD void applySlowReaction( std::uint8_t reaction );

        inline bool enterFastAssertion( AssertionInfo const& info ) {
            if ( CATCH_INTERNAL_LIKELY( g_fastAssertionState.enabled ) ) {
                g_fastAssertionState.lastKnownLineInfo = info.lineInfo;
                return true;
            }
            notifySlowAssertionStart( info );
            return false;
        }

        inline bool fastExprPassed(
            ITransientExpression const& expr,
            ResultDisposition::Flags resultDisposition ) noexcept {
            return expr.getResult() != isFalseTest( resultDisposition );
        }

        template <typename T>
        constexpr bool fastExprPassed(
            ExprLhs<T> const& expr,
            ResultDisposition::Flags resultDisposition ) {
            return expr.getFastResult() != isFalseTest( resultDisposition );
        }

        inline void recordFastAssertionPass() noexcept {
            g_fastAssertionState.lastPassed = true;
            g_fastAssertionState.clearMessageScopes = true;
            ++g_fastAssertionState.passedCount;
        }

        inline std::uint8_t handleFastOrSlowExpr(
            bool fast,
            AssertionInfo const& info,
            ITransientExpression const& expr ) {
            if ( CATCH_INTERNAL_LIKELY(
                     fast && fastExprPassed( expr, info.resultDisposition ) ) ) {
                recordFastAssertionPass();
                return 0;
            }
            return finishSlowAssertion( info, expr );
        }

        template <typename T>
        inline std::uint8_t handleFastOrSlowExpr(
            bool fast,
            AssertionInfo const& info,
            ExprLhs<T> const& expr ) {
            if ( CATCH_INTERNAL_LIKELY(
                     fast && fastExprPassed( expr, info.resultDisposition ) ) ) {
                recordFastAssertionPass();
                return 0;
            }
            return finishSlowAssertion( info, expr );
        }
#endif
    } // namespace Detail

    struct AssertionReaction {
        bool shouldDebugBreak = false;
        bool shouldThrow = false;
        bool shouldSkip = false;
    };

    class AssertionHandler {
        AssertionInfo m_assertionInfo;
        AssertionReaction m_reaction;
        bool m_completed = false;
        // Since all uses are hidden in the .cpp file, we can directly use
        // the final type and avoid going through virtual dispatch, without
        // massive compilation time overhead.
        RunContext& m_resultCapture;

        void finishIncomplete();

    public:
        AssertionHandler
            (   StringRef macroName,
                SourceLineInfo const& lineInfo,
                StringRef capturedExpression,
                ResultDisposition::Flags resultDisposition );
        ~AssertionHandler() {
            // We want the common fast path inlinable, and the virtual
            // dispatch in a function in single TU.
            if ( !m_completed ) { finishIncomplete(); }
        }


        template<typename T>
        constexpr void handleExpr( ExprLhs<T> const& expr ) {
            handleExpr( expr.makeUnaryExpr() );
        }
        void handleExpr( ITransientExpression const& expr );

        void handleMessage(ResultWas::OfType resultType, std::string&& message);

        void handleExceptionThrownAsExpected();
        void handleUnexpectedExceptionNotThrown();
        void handleExceptionNotThrownAsExpected();
        void handleThrowingCallSkipped();

        // Marking this as `noexcept` gives us measurable improvement
        // in optimized compilation times. Making it `noexcept` changes
        // what happens if the underlying code throws, **but** the only
        // way this can throw is if the reporter itself throws from
        // `assertionEnded`. However, in such case the process is going
        // to abort anyway, because we will enter `assertionEnded` again
        // from the (noexcept) destructor of `AssertionHandler` above.
        // In the future, all reporter event handlers will be marked
        // `noexcept` to make this limitation explicit.
        void handleUnexpectedInflightException() noexcept;
        // Ideally we could extend the logic above to more of the handle*
        // function, but right now it would worsen the behaviour of
        // preexisting custom reporters that throw from event handlers.

        void complete();

        // query
        auto allowThrows() const -> bool;
    };

    void handleExceptionMatchExpr( AssertionHandler& handler, std::string const& str );

} // namespace Catch

