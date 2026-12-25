// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Approx.hpp>
#include <Progmasoft/Catch3/Internal/LifetimeBound.hpp>
#include <Progmasoft/Catch3/Matchers/Matchers.hpp>
#include <Progmasoft/Catch3/ToString.hpp>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace Catch::Matchers
{
    namespace Detail
    {
        /// What the vector matchers share: they refer to what they compare a
        /// vector with, and say it after a label.
        template<typename Vector, typename Argument>
        class ComparedWith: public MatcherBase<Vector>
        {
        public:
            ComparedWith(const char *label, const Argument &argument)
                : label_(label)
                , argument_(argument)
            {}

        protected:
            [[nodiscard]] const Argument &
            Wanted() const
            {
                return argument_;
            }

        private:
            std::string
            describe() const final
            {
                return label_ + ::Catch::Detail::stringify(argument_);
            }

            const char *label_;
            const Argument &argument_;
        };

        template<typename T, typename AllocComp, typename AllocMatch>
        using ComparedVectors = ComparedWith<std::vector<T, AllocMatch>,
                                             std::vector<T, AllocComp>>;

        template<typename Vector, typename T>
        [[nodiscard]] bool
        Holds(const Vector &vector, const T &element)
        {
            return std::find(vector.begin(), vector.end(), element)
                   != vector.end();
        }
    } // namespace Detail

    template<typename T, typename Alloc>
    class VectorContainsElementMatcher final
        : public Detail::ComparedWith<std::vector<T, Alloc>, T>
    {
    public:
        explicit VectorContainsElementMatcher(const T &element)
            : Detail::ComparedWith<std::vector<T, Alloc>, T>("Contains: ",
                                                             element)
        {}

        bool
        match(const std::vector<T, Alloc> &vector) const override
        {
            return Detail::Holds(vector, this->Wanted());
        }
    };

    template<typename T, typename AllocComp, typename AllocMatch>
    class ContainsMatcher final
        : public Detail::ComparedVectors<T, AllocComp, AllocMatch>
    {
    public:
        explicit ContainsMatcher(const std::vector<T, AllocComp> &wanted)
            : Detail::ComparedVectors<T, AllocComp, AllocMatch>("Contains: ",
                                                                wanted)
        {}

        bool
        match(const std::vector<T, AllocMatch> &vector) const override
        {
            const auto &wanted = this->Wanted();
            return wanted.size() <= vector.size()
                   && std::all_of(wanted.begin(),
                                  wanted.end(),
                                  [&vector](const auto &element) {
                                      return Detail::Holds(vector, element);
                                  });
        }
    };

    template<typename T, typename AllocComp, typename AllocMatch>
    class EqualsMatcher final
        : public Detail::ComparedVectors<T, AllocComp, AllocMatch>
    {
    public:
        explicit EqualsMatcher(const std::vector<T, AllocComp> &wanted)
            : Detail::ComparedVectors<T, AllocComp, AllocMatch>("Equals: ",
                                                                wanted)
        {}

        bool
        match(const std::vector<T, AllocMatch> &vector) const override
        {
            // Elements need only ==, and the allocators may differ.
            return std::equal(vector.begin(),
                              vector.end(),
                              this->Wanted().begin(),
                              this->Wanted().end());
        }
    };

    template<typename T, typename AllocComp, typename AllocMatch>
    class ApproxMatcher final
        : public Detail::ComparedVectors<T, AllocComp, AllocMatch>
    {
    public:
        explicit ApproxMatcher(const std::vector<T, AllocComp> &wanted)
            : Detail::ComparedVectors<T, AllocComp, AllocMatch>("is approx: ",
                                                                wanted)
        {}

        bool
        match(const std::vector<T, AllocMatch> &vector) const override
        {
            return std::equal(vector.begin(),
                              vector.end(),
                              this->Wanted().begin(),
                              this->Wanted().end(),
                              [this](const auto &element, const auto &wanted) {
                                  return wanted == approx_(element);
                              });
        }

        template<typename Number>
        ApproxMatcher &
        epsilon(const Number &newEpsilon)
        {
            approx_.epsilon(newEpsilon);
            return *this;
        }

        template<typename Number>
        ApproxMatcher &
        margin(const Number &newMargin)
        {
            approx_.margin(newMargin);
            return *this;
        }

        template<typename Number>
        ApproxMatcher &
        scale(const Number &newScale)
        {
            approx_.scale(newScale);
            return *this;
        }

    private:
        // The function Approx below hides the class.
        ::Catch::Approx approx_ = ::Catch::Approx::custom();
    };

    template<typename T, typename AllocComp, typename AllocMatch>
    class UnorderedEqualsMatcher final
        : public Detail::ComparedVectors<T, AllocComp, AllocMatch>
    {
    public:
        explicit UnorderedEqualsMatcher(const std::vector<T, AllocComp> &wanted)
            : Detail::ComparedVectors<T, AllocComp, AllocMatch>(
                  "UnorderedEquals: ",
                  wanted)
        {}

        bool
        match(const std::vector<T, AllocMatch> &vector) const override
        {
            return std::is_permutation(vector.begin(),
                                       vector.end(),
                                       this->Wanted().begin(),
                                       this->Wanted().end());
        }
    };

    template<typename T, typename Alloc = std::allocator<T>>
    [[nodiscard]] VectorContainsElementMatcher<T, Alloc>
    VectorContains(const T &element CATCH_ATTR_LIFETIMEBOUND)
    {
        return VectorContainsElementMatcher<T, Alloc>{ element };
    }

    template<typename T,
             typename AllocComp = std::allocator<T>,
             typename AllocMatch = AllocComp>
    [[nodiscard]] ContainsMatcher<T, AllocComp, AllocMatch>
    Contains(const std::vector<T, AllocComp> &wanted CATCH_ATTR_LIFETIMEBOUND)
    {
        return ContainsMatcher<T, AllocComp, AllocMatch>{ wanted };
    }

    template<typename T,
             typename AllocComp = std::allocator<T>,
             typename AllocMatch = AllocComp>
    [[nodiscard]] EqualsMatcher<T, AllocComp, AllocMatch>
    Equals(const std::vector<T, AllocComp> &wanted CATCH_ATTR_LIFETIMEBOUND)
    {
        return EqualsMatcher<T, AllocComp, AllocMatch>{ wanted };
    }

    template<typename T,
             typename AllocComp = std::allocator<T>,
             typename AllocMatch = AllocComp>
    [[nodiscard]] ApproxMatcher<T, AllocComp, AllocMatch>
    Approx(const std::vector<T, AllocComp> &wanted CATCH_ATTR_LIFETIMEBOUND)
    {
        return ApproxMatcher<T, AllocComp, AllocMatch>{ wanted };
    }

    template<typename T,
             typename AllocComp = std::allocator<T>,
             typename AllocMatch = AllocComp>
    [[nodiscard]] UnorderedEqualsMatcher<T, AllocComp, AllocMatch>
    UnorderedEquals(
        const std::vector<T, AllocComp> &wanted CATCH_ATTR_LIFETIMEBOUND)
    {
        return UnorderedEqualsMatcher<T, AllocComp, AllocMatch>{ wanted };
    }
} // namespace Catch::Matchers
