// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Approx.hpp>
#include <Progmasoft/Catch3/Matchers/Matchers.hpp>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

namespace Catch::Matchers
{
    /// Matches a `std::vector` containing a single target element.
    template <typename T, typename Alloc>
    class VectorContainsElementMatcher final
        : public MatcherBase<std::vector<T, Alloc>>
    {
        T const &target_;

    public:
        explicit VectorContainsElementMatcher(T const &target)
            : target_(target)
        {}

        [[nodiscard]] bool
        match(std::vector<T, Alloc> const &candidate) const override
        {
            return std::find(candidate.begin(), candidate.end(), target_)
                   != candidate.end();
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "Contains: " + Catch::Detail::stringify(target_);
        }
    };

    /// Matches a `std::vector` containing every element of a reference vector.
    template <typename T, typename AllocComp, typename AllocMatch>
    class ContainsMatcher final
        : public MatcherBase<std::vector<T, AllocMatch>>
    {
        std::vector<T, AllocComp> const &required_;

    public:
        explicit ContainsMatcher(std::vector<T, AllocComp> const &required)
            : required_(required)
        {}

        [[nodiscard]] bool
        match(std::vector<T, AllocMatch> const &candidate) const override
        {
            if (required_.size() > candidate.size())
            {
                return false;
            }
            for (auto const &needle : required_)
            {
                if (std::find(candidate.begin(), candidate.end(), needle)
                    == candidate.end())
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "Contains: " + Catch::Detail::stringify(required_);
        }
    };

    /// Matches a `std::vector` equal element-by-element to a reference vector.
    template <typename T, typename AllocComp, typename AllocMatch>
    class EqualsMatcher final
        : public MatcherBase<std::vector<T, AllocMatch>>
    {
        std::vector<T, AllocComp> const &expected_;

    public:
        explicit EqualsMatcher(std::vector<T, AllocComp> const &expected)
            : expected_(expected)
        {}

        [[nodiscard]] bool
        match(std::vector<T, AllocMatch> const &candidate) const override
        {
            if (expected_.size() != candidate.size())
            {
                return false;
            }
            for (std::size_t idx = 0; idx < candidate.size(); ++idx)
            {
                if (!(expected_[idx] == candidate[idx]))
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "Equals: " + Catch::Detail::stringify(expected_);
        }
    };

    /// Matches a `std::vector` approximately equal to a reference vector.
    template <typename T, typename AllocComp, typename AllocMatch>
    class ApproxMatcher final
        : public MatcherBase<std::vector<T, AllocMatch>>
    {
        std::vector<T, AllocComp> const &expected_;
        mutable Catch::Approx tolerance_ = Catch::Approx::custom();

    public:
        explicit ApproxMatcher(std::vector<T, AllocComp> const &expected)
            : expected_(expected)
        {}

        [[nodiscard]] bool
        match(std::vector<T, AllocMatch> const &candidate) const override
        {
            if (expected_.size() != candidate.size())
            {
                return false;
            }
            for (std::size_t idx = 0; idx < candidate.size(); ++idx)
            {
                if (expected_[idx] != tolerance_(candidate[idx]))
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "is approx: " + Catch::Detail::stringify(expected_);
        }

        template <typename = std::enable_if_t<std::is_constructible_v<double, T>>>
        ApproxMatcher &
        epsilon(T const &newEpsilon)
        {
            tolerance_.epsilon(static_cast<double>(newEpsilon));
            return *this;
        }

        template <typename = std::enable_if_t<std::is_constructible_v<double, T>>>
        ApproxMatcher &
        margin(T const &newMargin)
        {
            tolerance_.margin(static_cast<double>(newMargin));
            return *this;
        }

        template <typename = std::enable_if_t<std::is_constructible_v<double, T>>>
        ApproxMatcher &
        scale(T const &newScale)
        {
            tolerance_.scale(static_cast<double>(newScale));
            return *this;
        }
    };

    /// Matches a `std::vector` equal to a reference vector up to permutation.
    template <typename T, typename AllocComp, typename AllocMatch>
    class UnorderedEqualsMatcher final
        : public MatcherBase<std::vector<T, AllocMatch>>
    {
        std::vector<T, AllocComp> const &expected_;

    public:
        explicit UnorderedEqualsMatcher(
            std::vector<T, AllocComp> const &expected)
            : expected_(expected)
        {}

        [[nodiscard]] bool
        match(std::vector<T, AllocMatch> const &candidate) const override
        {
            if (expected_.size() != candidate.size())
            {
                return false;
            }
            return std::is_permutation(expected_.begin(),
                                       expected_.end(),
                                       candidate.begin());
        }

        [[nodiscard]] std::string
        describe() const override
        {
            return "UnorderedEquals: " + Catch::Detail::stringify(expected_);
        }
    };

    template <typename T,
              typename AllocComp = std::allocator<T>,
              typename AllocMatch = AllocComp>
    [[nodiscard]] ContainsMatcher<T, AllocComp, AllocMatch>
    Contains(std::vector<T, AllocComp> const &comparator)
    {
        return ContainsMatcher<T, AllocComp, AllocMatch>(comparator);
    }

    template <typename T, typename Alloc = std::allocator<T>>
    [[nodiscard]] VectorContainsElementMatcher<T, Alloc>
    VectorContains(T const &comparator)
    {
        return VectorContainsElementMatcher<T, Alloc>(comparator);
    }

    template <typename T,
              typename AllocComp = std::allocator<T>,
              typename AllocMatch = AllocComp>
    [[nodiscard]] EqualsMatcher<T, AllocComp, AllocMatch>
    Equals(std::vector<T, AllocComp> const &comparator)
    {
        return EqualsMatcher<T, AllocComp, AllocMatch>(comparator);
    }

    template <typename T,
              typename AllocComp = std::allocator<T>,
              typename AllocMatch = AllocComp>
    [[nodiscard]] ApproxMatcher<T, AllocComp, AllocMatch>
    Approx(std::vector<T, AllocComp> const &comparator)
    {
        return ApproxMatcher<T, AllocComp, AllocMatch>(comparator);
    }

    template <typename T,
              typename AllocComp = std::allocator<T>,
              typename AllocMatch = AllocComp>
    [[nodiscard]] UnorderedEqualsMatcher<T, AllocComp, AllocMatch>
    UnorderedEquals(std::vector<T, AllocComp> const &target)
    {
        return UnorderedEqualsMatcher<T, AllocComp, AllocMatch>(target);
    }
} // namespace Catch::Matchers
