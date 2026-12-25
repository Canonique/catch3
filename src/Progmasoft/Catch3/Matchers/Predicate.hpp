// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Matchers.hpp>

#include <string>
#include <type_traits>
#include <utility>

namespace Catch::Matchers
{
    namespace Detail
    {
        [[nodiscard]] std::string
        finalizeDescription(std::string const &desc);
    } // namespace Detail

    /// Typed matcher delegating `match` to a user-supplied boolean callable.
    template <typename T, typename Predicate>
    class PredicateMatcher final: public MatcherBase<T>
    {
        Predicate predicate_;
        std::string description_;

    public:
        PredicateMatcher(Predicate &&predicate, std::string const &description)
            : predicate_(std::forward<Predicate>(predicate))
            , description_(Detail::finalizeDescription(description))
        {}

        [[nodiscard]] bool
        match(T const &candidate) const override
        {
            return predicate_(candidate);
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return description_;
        }
    };

    template <typename T, typename Pred>
    [[nodiscard]] PredicateMatcher<T, Pred>
    Predicate(Pred &&predicate, std::string const &description = "")
    {
        static_assert(std::is_invocable_v<Pred, T>,
                      "Predicate not callable with argument T");
        static_assert(std::is_same_v<bool, std::invoke_result_t<Pred, T>>,
                      "Predicate does not return bool");
        return PredicateMatcher<T, Pred>(std::forward<Pred>(predicate),
                                         description);
    }
} // namespace Catch::Matchers
