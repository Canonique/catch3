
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
        // massive compilation time overhead. Null while deferred on the
        // inline fast path.
        RunContext* m_resultCapture = nullptr;

        void startSlow();
        void handleExprSlow( ITransientExpression const& expr );
        void completeSlow();
        void finishIncomplete();
        RunContext& ensureResultCapture();

    public:
        AssertionHandler
            (   StringRef macroName,
                SourceLineInfo const& lineInfo,
                StringRef capturedExpression,
                ResultDisposition::Flags resultDisposition )
        :   m_assertionInfo{ macroName, lineInfo, capturedExpression, resultDisposition }
        {
#if !defined( CATCH_CONFIG_THREAD_SAFE_ASSERTIONS )
            if ( Detail::g_fastAssertionState.enabled ) {
                Detail::g_fastAssertionState.lastKnownLineInfo = lineInfo;
            } else {
                startSlow();
            }
#else
            startSlow();
#endif
        }
        ~AssertionHandler() {
            // We want the common fast path inlinable, and the virtual
            // dispatch in a function in single TU.
            if ( !m_completed ) { finishIncomplete(); }
        }


        template<typename T>
        constexpr void handleExpr( ExprLhs<T> const& expr ) {
            handleExpr( expr.makeUnaryExpr() );
        }
        void handleExpr( ITransientExpression const& expr ) {
#if !defined( CATCH_CONFIG_THREAD_SAFE_ASSERTIONS )
            if ( Detail::g_fastAssertionState.enabled &&
                 expr.getResult() != isFalseTest( m_assertionInfo.resultDisposition ) ) {
                Detail::g_fastAssertionState.lastPassed = true;
                Detail::g_fastAssertionState.clearMessageScopes = true;
                ++Detail::g_fastAssertionState.passedCount;
                m_completed = true;
                return;
            }
#endif
            handleExprSlow( expr );
        }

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

        void complete() {
            if ( m_completed ) { return; }
            completeSlow();
        }

        // query
        auto allowThrows() const -> bool;
    };

    void handleExceptionMatchExpr( AssertionHandler& handler, std::string const& str );

} // namespace Catch

