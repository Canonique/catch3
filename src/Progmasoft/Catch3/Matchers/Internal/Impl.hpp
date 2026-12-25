// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Internal/AssertionHandler.hpp>
#include <Progmasoft/Catch3/Internal/Decomposer.hpp>
#include <Progmasoft/Catch3/ToString.hpp>
#include <ostream>
#include <string>
#include <type_traits>

namespace Catch
{
    namespace Matchers
    {
        template<typename T>
        class MatcherBase;

        namespace Detail
        {
            /// A value put to a matcher, as the reporters see it. Both are
            /// only referred to, so it lives no longer than the assertion.
            template<typename Value, typename Matcher>
            class MatcherExpression final: public ITransientExpression
            {
            public:
                MatcherExpression(Value &value, const Matcher &matcher)
                    : ITransientExpression{ &Print,
                                            true,
                                            static_cast<bool>(
                                                matcher.match(value)) }
                    , value_(value)
                    , matcher_(matcher)
                {}

            private:
                static void
                Print(const void *self, std::ostream &out)
                {
                    // The stream operator passes the address of the base.
                    const auto &expression
                        = *static_cast<const MatcherExpression *>(
                            static_cast<const ITransientExpression *>(self));
                    out << ::Catch::Detail::stringify(expression.value_) << ' '
                        << expression.matcher_.toString();
                }

                Value &value_;
                const Matcher &matcher_;
            };

            /// Puts `value`, which may be a temporary, to `matcher`.
            template<typename Value, typename Matcher>
            [[nodiscard]] MatcherExpression<std::remove_reference_t<Value>,
                                            Matcher>
            Judge(Value &&value, const Matcher &matcher)
            {
                return { value, matcher };
            }
        } // namespace Detail
    } // namespace Matchers

    /// A matcher of the message of an exception.
    using StringMatcher = Matchers::MatcherBase<std::string>;

    /// Puts the message of the exception in flight to `matcher`.
    void
    handleExceptionMatchExpr(AssertionHandler &handler,
                             const StringMatcher &matcher);
} // namespace Catch
