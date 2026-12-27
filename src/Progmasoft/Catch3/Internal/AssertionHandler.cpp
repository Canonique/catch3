
//              Copyright Catch2 Authors
// Distributed under the Boost Software License, Version 1.0.
//   (See accompanying file LICENSE.txt or copy at
//        https://www.boost.org/LICENSE_1_0.txt)

// SPDX-License-Identifier: BSL-1.0
#include <Progmasoft/Catch3/Internal/AssertionHandler.hpp>
#include <Progmasoft/Catch3/Interfaces/IResultCapture.hpp>
#include <Progmasoft/Catch3/Interfaces/IConfig.hpp>
#include <Progmasoft/Catch3/Interfaces/IRegistryHub.hpp>
#include <Progmasoft/Catch3/Internal/Context.hpp>
#include <Progmasoft/Catch3/Internal/Debugger.hpp>
#include <Progmasoft/Catch3/Internal/RunContext.hpp>
#include <Progmasoft/Catch3/Internal/TestFailureException.hpp>
#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <utility>

namespace Catch {

    namespace {
        std::uint8_t encodeReaction( AssertionReaction const& reaction ) noexcept {
            std::uint8_t bits = 0;
            if ( reaction.shouldDebugBreak ) { bits |= 1U; }
            if ( reaction.shouldThrow ) { bits |= 2U; }
            if ( reaction.shouldSkip ) { bits |= 4U; }
            return bits;
        }

        void applyEncodedReaction( std::uint8_t bits ) {
            if ( ( bits & 1U ) != 0U ) {
                // If you find your debugger stopping you here then go one level
                // up on the call-stack for the code that caused it (typically a
                // failed assertion).
                // (To go back to the test and change execution, jump over the
                // throw, next.)
                CATCH_BREAK_INTO_DEBUGGER();
            }
            if ( ( bits & 2U ) != 0U ) {
                throw_test_failure_exception();
            }
            if ( ( bits & 4U ) != 0U ) {
                throw_test_skip_exception();
            }
        }

        void finishReaction( AssertionReaction const& reaction ) {
            applyEncodedReaction( encodeReaction( reaction ) );
        }
    } // namespace

#if !defined( CATCH_CONFIG_THREAD_SAFE_ASSERTIONS )
    namespace Detail {
        void notifySlowAssertionStart(
            StringRef macroName,
            SourceLineInfo const& lineInfo,
            StringRef capturedExpression,
            ResultDisposition::Flags resultDisposition ) {
            AssertionInfo const info{
                macroName, lineInfo, capturedExpression, resultDisposition };
            static_cast<RunContext&>( getResultCapture() )
                .notifyAssertionStarted( info );
        }

        std::uint8_t finishSlowAssertion(
            StringRef macroName,
            SourceLineInfo const& lineInfo,
            StringRef capturedExpression,
            ResultDisposition::Flags resultDisposition,
            ITransientExpression const& expr ) {
            AssertionInfo const info{
                macroName, lineInfo, capturedExpression, resultDisposition };
            AssertionReaction reaction;
            static_cast<RunContext&>( getResultCapture() )
                .handleExpr( info, expr, reaction );
            return encodeReaction( reaction );
        }

        std::uint8_t finishSlowAssertionException(
            StringRef macroName,
            SourceLineInfo const& lineInfo,
            StringRef capturedExpression,
            ResultDisposition::Flags resultDisposition ) noexcept {
            AssertionInfo const info{
                macroName, lineInfo, capturedExpression, resultDisposition };
            AssertionReaction reaction;
            static_cast<RunContext&>( getResultCapture() )
                .handleUnexpectedInflightException(
                    info, Catch::translateActiveException(), reaction );
            return encodeReaction( reaction );
        }

        void applySlowReaction( std::uint8_t reaction ) {
            applyEncodedReaction( reaction );
        }
    } // namespace Detail
#endif

    AssertionHandler::AssertionHandler
        (   StringRef macroName,
            SourceLineInfo const& lineInfo,
            StringRef capturedExpression,
            ResultDisposition::Flags resultDisposition )
    :   m_assertionInfo{ macroName, lineInfo, capturedExpression, resultDisposition },
        m_resultCapture( static_cast<RunContext&>( getResultCapture() ) )
    {
        m_resultCapture.notifyAssertionStarted( m_assertionInfo );
    }

    void AssertionHandler::finishIncomplete() {
        m_resultCapture.handleIncomplete( m_assertionInfo );
    }

    void AssertionHandler::handleExpr( ITransientExpression const& expr ) {
        m_resultCapture.handleExpr( m_assertionInfo, expr, m_reaction );
    }
    void AssertionHandler::handleMessage(ResultWas::OfType resultType, std::string&& message) {
        m_resultCapture.handleMessage( m_assertionInfo, resultType, std::move( message ), m_reaction );
    }

    auto AssertionHandler::allowThrows() const -> bool {
        return getCurrentContext().getConfig()->allowThrows();
    }

    void AssertionHandler::complete() {
        m_completed = true;
        finishReaction( m_reaction );
    }

    void AssertionHandler::handleUnexpectedInflightException() noexcept {
        m_resultCapture.handleUnexpectedInflightException( m_assertionInfo, Catch::translateActiveException(), m_reaction );
    }

    void AssertionHandler::handleExceptionThrownAsExpected() {
        m_resultCapture.handleNonExpr(m_assertionInfo, ResultWas::Ok, m_reaction);
    }
    void AssertionHandler::handleExceptionNotThrownAsExpected() {
        m_resultCapture.handleNonExpr(m_assertionInfo, ResultWas::Ok, m_reaction);
    }

    void AssertionHandler::handleUnexpectedExceptionNotThrown() {
        m_resultCapture.handleUnexpectedExceptionNotThrown( m_assertionInfo, m_reaction );
    }

    void AssertionHandler::handleThrowingCallSkipped() {
        m_resultCapture.handleNonExpr(m_assertionInfo, ResultWas::Ok, m_reaction);
    }

    // This is the overload that takes a string and infers the Equals matcher from it
    // The more general overload, that takes any string matcher, is in catch_capture_matchers.cpp
    void handleExceptionMatchExpr( AssertionHandler& handler, std::string const& str ) {
        handleExceptionMatchExpr( handler, Matchers::Equals( str ) );
    }

} // namespace Catch
