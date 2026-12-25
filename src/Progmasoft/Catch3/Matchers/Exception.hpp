// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Matchers.hpp>

#include <exception>
#include <string>
#include <utility>

namespace Catch::Matchers
{
    /// Matches a `std::exception` whose `what()` equals a fixed string.
    class ExceptionMessageMatcher final: public MatcherBase<std::exception>
    {
        std::string expected_;

    public:
        explicit ExceptionMessageMatcher(std::string const &message)
            : expected_(message)
        {}

        [[nodiscard]] bool
        match(std::exception const &thrown) const override;

        [[nodiscard]] std::string
        describe() const override;
    };

    [[nodiscard]] ExceptionMessageMatcher
    Message(std::string const &message);

    /// Matches a `std::exception` whose `what()` satisfies a string matcher.
    template <typename StringMatcherType>
    class ExceptionMessageMatchesMatcher final
        : public MatcherBase<std::exception>
    {
        StringMatcherType inner_;

    public:
        explicit ExceptionMessageMatchesMatcher(StringMatcherType inner)
            : inner_(std::move(inner))
        {}

        [[nodiscard]] bool
        match(std::exception const &thrown) const override
        {
            return inner_.match(thrown.what());
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return " matches \"" + inner_.describe() + '"';
        }
    };

    template <typename StringMatcherType>
    [[nodiscard]] ExceptionMessageMatchesMatcher<StringMatcherType>
    MessageMatches(StringMatcherType &&matcher)
    {
        return ExceptionMessageMatchesMatcher<StringMatcherType>{
            std::forward<StringMatcherType>(matcher)
        };
    }
} // namespace Catch::Matchers
