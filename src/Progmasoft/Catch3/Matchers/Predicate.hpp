// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Matchers.hpp>
#include <string>
#include <type_traits>
#include <utility>

namespace Catch::Matchers
{
    /// Matches the values a callable accepts.
    template<typename T, typename Test>
    class PredicateMatcher final: public MatcherBase<T>
    {
        static_assert(
            std::is_same_v<std::invoke_result_t<const Test &, const T &>, bool>,
            "A predicate takes a T and returns exactly bool.");

    public:
        PredicateMatcher(Test test, std::string description)
            : test_(std::move(test))
            , description_(std::move(description))
        {}

        bool
        match(const T &value) const override
        {
            return test_(value);
        }

    private:
        std::string
        describe() const override
        {
            if (description_.empty())
            {
                return "matches undescribed predicate";
            }
            return "matches predicate: \"" + description_ + '"';
        }

        Test test_;
        std::string description_;
    };

    template<typename T, typename Test>
    [[nodiscard]] PredicateMatcher<T, std::decay_t<Test>>
    Predicate(Test &&test, std::string description = "")
    {
        return { std::forward<Test>(test), std::move(description) };
    }
} // namespace Catch::Matchers
