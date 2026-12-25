// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Matchers.hpp>
#include <exception>
#include <string>
#include <utility>

namespace Catch::Matchers
{
    /// Matches an exception with a given message.
    class ExceptionMessageMatcher final: public MatcherBase<std::exception>
    {
    public:
        explicit ExceptionMessageMatcher(std::string message);

        bool
        match(const std::exception &exception) const override;

    private:
        std::string
        describe() const override;

        std::string message_;
    };

    /// Puts the message of an exception to a matcher of strings.
    template<typename Matcher>
    class ExceptionMessageMatchesMatcher final
        : public MatcherBase<std::exception>
    {
    public:
        explicit ExceptionMessageMatchesMatcher(Matcher &&matcher)
            : matcher_(std::forward<Matcher>(matcher))
        {}

        bool
        match(const std::exception &exception) const override
        {
            return matcher_.match(std::string{ exception.what() });
        }

    private:
        std::string
        describe() const override
        {
            return " matches \"" + matcher_.toString() + '"';
        }

        Matcher matcher_;
    };

    namespace Detail
    {
        template<typename Matcher>
        inline constexpr bool
            kBorrowsOperands<ExceptionMessageMatchesMatcher<Matcher>>
            = kBorrows<Matcher>;
    } // namespace Detail

    [[nodiscard]] ExceptionMessageMatcher
    Message(std::string message);

    template<typename Matcher>
    [[nodiscard]] ExceptionMessageMatchesMatcher<Matcher>
    MessageMatches(Matcher &&matcher)
    {
        return ExceptionMessageMatchesMatcher<Matcher>{ std::forward<Matcher>(
            matcher) };
    }
} // namespace Catch::Matchers
