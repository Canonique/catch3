// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Matchers.hpp>
#include <Progmasoft/Catch3/Matchers/Templated.hpp>
#include <Progmasoft/Catch3/Matchers/Vector.hpp>
#include <Progmasoft/Catch3/ToString.hpp>
#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// Owning argument matchers and combinators for `CATCH3_EXPECT_CALL` and
// `CATCH3_ON_CALL`: `Any`, `Where`, `AllOf`, `AnyOf` and `Not`. Each owns
// its parts by value so temporary Catch matchers and values stay alive until
// the mock is called.

namespace Canonique::Catch3
{
    /// Accepts any value of an argument.
    struct AnyArgument final
    {};
    inline constexpr AnyArgument Any{};

    /// Accepts the values `predicate` accepts; `description` names it in
    /// reports.
    template<typename Predicate>
    struct WhereArgument final
    {
        Predicate Test;
        std::string Description;
    };

    template<typename Predicate>
    [[nodiscard]] WhereArgument<std::decay_t<Predicate>>
    Where(Predicate &&predicate, std::string description)
    {
        return { std::forward<Predicate>(predicate), std::move(description) };
    }

    namespace Detail
    {
        /// A C string in a combinator. The combinator may outlive the
        /// characters, so they are copied; the pointer is kept for arguments
        /// that are pointers but no strings, and null stays null.
        struct OwnedCString final
        {
            explicit OwnedCString(const char *text)
                : Pointer(text)
            {
                if (text != nullptr)
                {
                    Text.emplace(text);
                }
            }

            const char *Pointer;
            std::optional<std::string> Text;
        };

        /// What a combinator keeps of a part: text by value, all else as it
        /// is.
        template<typename Part>
        struct OwnedPart
        {
            using Type = Part;
        };
        template<>
        struct OwnedPart<const char *>
        {
            using Type = OwnedCString;
        };
        template<>
        struct OwnedPart<char *>
        {
            using Type = OwnedCString;
        };
        template<>
        struct OwnedPart<std::string_view>
        {
            using Type = std::string;
        };
        template<typename Part>
        using OwnedPartT = typename OwnedPart<std::decay_t<Part>>::Type;
    } // namespace Detail

    /// Accepts a value when every sub-matcher accepts it. Owns its parts, so
    /// temporary Catch matchers, values, `Where`, and nested combinators stay
    /// alive when the mock is called.
    template<typename... Parts>
    struct AllOfArgument final
    {
        std::tuple<Parts...> PartsTuple;
    };

    /// Combines argument matchers so all of them must accept the call's
    /// argument, owning every part by value.
    template<typename... Parts>
    [[nodiscard]] AllOfArgument<Detail::OwnedPartT<Parts>...>
    AllOf(Parts &&...parts)
    {
        static_assert(sizeof...(Parts) > 0,
                      "AllOf requires at least one argument matcher.");
        return { std::tuple<Detail::OwnedPartT<Parts>...>{
            Detail::OwnedPartT<Parts>(std::forward<Parts>(parts))... } };
    }

    /// Accepts a value when at least one sub-matcher accepts it. Owns its
    /// parts, so temporary Catch matchers, values, `Where`, and nested
    /// combinators stay alive when the mock is called.
    template<typename... Parts>
    struct AnyOfArgument final
    {
        std::tuple<Parts...> PartsTuple;
    };

    /// Combines argument matchers so at least one of them must accept the
    /// call's argument, owning every part by value.
    template<typename... Parts>
    [[nodiscard]] AnyOfArgument<Detail::OwnedPartT<Parts>...>
    AnyOf(Parts &&...parts)
    {
        static_assert(sizeof...(Parts) > 0,
                      "AnyOf requires at least one argument matcher.");
        return { std::tuple<Detail::OwnedPartT<Parts>...>{
            Detail::OwnedPartT<Parts>(std::forward<Parts>(parts))... } };
    }

    /// Accepts a value when `Inner` does not accept it. Owns `Inner`, so a
    /// temporary Catch matcher, value, `Where`, or nested combinator stays
    /// alive when the mock is called.
    template<typename Part>
    struct NotArgument final
    {
        Part Inner;
    };

    /// Negates an argument matcher, owning it by value.
    template<typename Part>
    [[nodiscard]] NotArgument<Detail::OwnedPartT<Part>>
    Not(Part &&part)
    {
        return { Detail::OwnedPartT<Part>(std::forward<Part>(part)) };
    }

    namespace Detail
    {
        template<typename T>
        struct IsWhereArgument: std::false_type
        {
        };
        template<typename Predicate>
        struct IsWhereArgument<WhereArgument<Predicate>>: std::true_type
        {
        };

        template<typename T>
        struct IsAllOfArgument: std::false_type
        {
        };
        template<typename... Parts>
        struct IsAllOfArgument<AllOfArgument<Parts...>>: std::true_type
        {
        };

        template<typename T>
        struct IsAnyOfArgument: std::false_type
        {
        };
        template<typename... Parts>
        struct IsAnyOfArgument<AnyOfArgument<Parts...>>: std::true_type
        {
        };

        template<typename T>
        struct IsNotArgument: std::false_type
        {
        };
        template<typename Part>
        struct IsNotArgument<NotArgument<Part>>: std::true_type
        {
        };

        template<typename T>
        struct IsComposedMatcher: std::false_type
        {
        };
        template<typename T>
        struct IsComposedMatcher<Catch::Matchers::Detail::MatchAllOf<T>>
            : std::true_type
        {
        };
        template<typename T>
        struct IsComposedMatcher<Catch::Matchers::Detail::MatchAnyOf<T>>
            : std::true_type
        {
        };
        template<typename T>
        struct IsComposedMatcher<Catch::Matchers::Detail::MatchNotOf<T>>
            : std::true_type
        {
        };
        template<typename... Ts>
        struct IsComposedMatcher<
            Catch::Matchers::Detail::MatchAllOfGeneric<Ts...>>: std::true_type
        {
        };
        template<typename... Ts>
        struct IsComposedMatcher<
            Catch::Matchers::Detail::MatchAnyOfGeneric<Ts...>>: std::true_type
        {
        };
        template<typename T>
        struct IsComposedMatcher<Catch::Matchers::Detail::MatchNotOfGeneric<T>>
            : std::true_type
        {
        };

        /// Catch's vector matchers refer to what they compare with.
        template<typename T>
        struct HoldsReference: std::false_type
        {
        };
        template<typename T, typename Alloc>
        struct HoldsReference<
            Catch::Matchers::VectorContainsElementMatcher<T, Alloc>>
            : std::true_type
        {
        };
        template<typename T, typename AllocComp, typename AllocMatch>
        struct HoldsReference<
            Catch::Matchers::ContainsMatcher<T, AllocComp, AllocMatch>>
            : std::true_type
        {
        };
        template<typename T, typename AllocComp, typename AllocMatch>
        struct HoldsReference<
            Catch::Matchers::EqualsMatcher<T, AllocComp, AllocMatch>>
            : std::true_type
        {
        };
        template<typename T, typename AllocComp, typename AllocMatch>
        struct HoldsReference<
            Catch::Matchers::ApproxMatcher<T, AllocComp, AllocMatch>>
            : std::true_type
        {
        };
        template<typename T, typename AllocComp, typename AllocMatch>
        struct HoldsReference<
            Catch::Matchers::UnorderedEqualsMatcher<T, AllocComp, AllocMatch>>
            : std::true_type
        {
        };

        /// Whether two integers have the same value, whatever their types.
        template<typename Left, typename Right>
        [[nodiscard]] constexpr bool
        SameInteger(Left left, Right right) noexcept
        {
            if constexpr (std::is_signed_v<Left> == std::is_signed_v<Right>)
            {
                return left == right;
            }
            else if constexpr (std::is_signed_v<Left>)
            {
                return left >= 0
                       && static_cast<std::make_unsigned_t<Left>>(left)
                              == right;
            }
            else
            {
                return right >= 0
                       && left
                              == static_cast<std::make_unsigned_t<Right>>(
                                  right);
            }
        }

        /// How one argument of a call is judged.
        template<typename Argument>
        struct ArgumentMatcher final
        {
            std::function<bool(const Argument &)> Test;
            std::string Description;
        };

        template<typename Argument, typename Expected>
        [[nodiscard]] ArgumentMatcher<Argument>
        MakeArgumentMatcher(Expected &&expected);

        template<typename Argument, typename Tuple>
        [[nodiscard]] std::vector<ArgumentMatcher<Argument>>
        CollectMatchers(Tuple &&parts)
        {
            return std::apply(
                [](auto &&...part) {
                    std::vector<ArgumentMatcher<Argument>> compiled;
                    compiled.reserve(sizeof...(part));
                    (compiled.push_back(MakeArgumentMatcher<Argument>(
                         std::forward<decltype(part)>(part))),
                     ...);
                    return compiled;
                },
                std::forward<Tuple>(parts));
        }

        template<typename Argument>
        [[nodiscard]] std::string
        JoinMatcherDescriptions(
            const std::vector<ArgumentMatcher<Argument>> &parts,
            const char *separator)
        {
            std::string description = "( ";
            for (std::size_t index = 0; index < parts.size(); ++index)
            {
                if (index > 0)
                {
                    description += separator;
                }
                description += parts[index].Description;
            }
            description += " )";
            return description;
        }

        template<typename Argument, typename Tuple>
        [[nodiscard]] ArgumentMatcher<Argument>
        MakeAllOfMatcher(Tuple &&parts)
        {
            auto compiled
                = std::make_shared<std::vector<ArgumentMatcher<Argument>>>(
                    CollectMatchers<Argument>(std::forward<Tuple>(parts)));
            auto description = JoinMatcherDescriptions(*compiled, " and ");
            return { [compiled](const Argument &value) {
                        return std::all_of(
                            compiled->begin(),
                            compiled->end(),
                            [&value](const ArgumentMatcher<Argument> &part) {
                                return part.Test(value);
                            });
                    },
                     std::move(description) };
        }

        template<typename Argument, typename Tuple>
        [[nodiscard]] ArgumentMatcher<Argument>
        MakeAnyOfMatcher(Tuple &&parts)
        {
            auto compiled
                = std::make_shared<std::vector<ArgumentMatcher<Argument>>>(
                    CollectMatchers<Argument>(std::forward<Tuple>(parts)));
            auto description = JoinMatcherDescriptions(*compiled, " or ");
            return { [compiled](const Argument &value) {
                        return std::any_of(
                            compiled->begin(),
                            compiled->end(),
                            [&value](const ArgumentMatcher<Argument> &part) {
                                return part.Test(value);
                            });
                    },
                     std::move(description) };
        }

        template<typename Argument, typename Expected>
        [[nodiscard]] ArgumentMatcher<Argument>
        MakeArgumentMatcher(Expected &&expected)
        {
            using Stored = std::decay_t<Expected>;
            if constexpr (std::is_same_v<Stored, AnyArgument>)
            {
                return { [](const Argument &) {
                            return true;
                        },
                         "any" };
            }
            else if constexpr (IsWhereArgument<Stored>::value)
            {
                if constexpr (std::is_lvalue_reference_v<Expected>)
                {
                    return { expected.Test, expected.Description };
                }
                else
                {
                    return { std::move(expected.Test),
                             std::move(expected.Description) };
                }
            }
            else if constexpr (std::is_same_v<Stored, OwnedCString>)
            {
                if constexpr (std::is_constructible_v<std::string, Argument>)
                {
                    if (expected.Text)
                    {
                        return MakeArgumentMatcher<Argument>(*expected.Text);
                    }
                }
                return MakeArgumentMatcher<Argument>(expected.Pointer);
            }
            else if constexpr (IsAllOfArgument<Stored>::value)
            {
                return MakeAllOfMatcher<Argument>(
                    std::forward<Expected>(expected).PartsTuple);
            }
            else if constexpr (IsAnyOfArgument<Stored>::value)
            {
                return MakeAnyOfMatcher<Argument>(
                    std::forward<Expected>(expected).PartsTuple);
            }
            else if constexpr (IsNotArgument<Stored>::value)
            {
                auto inner = std::make_shared<ArgumentMatcher<Argument>>(
                    MakeArgumentMatcher<Argument>(
                        std::forward<Expected>(expected).Inner));
                auto description = "not " + inner->Description;
                return { [inner](const Argument &value) {
                            return !inner->Test(value);
                        },
                         std::move(description) };
            }
            else if constexpr (std::is_base_of_v<
                                   Catch::Matchers::MatcherUntypedBase,
                                   Stored>)
            {
                static_assert(!IsComposedMatcher<Stored>::value,
                              "A composed matcher refers to temporaries that "
                              "are gone when the mock is called; use AllOf, "
                              "AnyOf, Not or Where.");
                static_assert(!HoldsReference<Stored>::value,
                              "A vector matcher refers to its vector, which "
                              "can be gone when the mock is called; use "
                              "Where.");
                auto matcher = std::make_shared<Stored>(
                    std::forward<Expected>(expected));
                auto description = matcher->toString();
                return { [matcher](const Argument &value) {
                            return matcher->match(value);
                        },
                         std::move(description) };
            }
            else if constexpr (!std::is_null_pointer_v<Stored>
                               && std::is_constructible_v<std::string, Stored>
                               && std::is_constructible_v<std::string,
                                                          Argument>)
            {
                // Strings are compared by value, also as `const char *`.
                if constexpr (std::is_pointer_v<Stored>)
                {
                    if (expected == nullptr)
                    {
                        return { []([[maybe_unused]] const Argument &value) {
                                    if constexpr (std::is_pointer_v<Argument>)
                                    {
                                        return value == nullptr;
                                    }
                                    else
                                    {
                                        return false;
                                    }
                                },
                                 "nullptr" };
                    }
                }
                std::string text{ std::forward<Expected>(expected) };
                auto description = Catch::Detail::stringify(text);
                return { [text = std::move(text)](const Argument &value) {
                            if constexpr (std::is_pointer_v<Argument>)
                            {
                                return value != nullptr && text == value;
                            }
                            else
                            {
                                return text == value;
                            }
                        },
                         std::move(description) };
            }
            else if constexpr (std::is_integral_v<Argument>
                               && std::is_integral_v<Stored>
                               && !std::is_same_v<Argument, bool>
                               && !std::is_same_v<Stored, bool>)
            {
                // A literal is an int, whatever the type of the parameter.
                const Stored value = expected;
                return { [value](const Argument &argument) {
                            return SameInteger(argument, value);
                        },
                         Catch::Detail::stringify(value) };
            }
            else
            {
                auto description = Catch::Detail::stringify(expected);
                return { [value = std::forward<Expected>(expected)](
                             const Argument &argument) {
                            return argument == value;
                        },
                         std::move(description) };
            }
        }
    } // namespace Detail
} // namespace Canonique::Catch3
