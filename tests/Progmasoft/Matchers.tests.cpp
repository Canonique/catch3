// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Matchers/All.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
    namespace Matchers = Catch::Matchers;

    template<typename Left, typename Right, typename = void>
    struct CanBeAnded: std::false_type
    {
    };
    template<typename Left, typename Right>
    struct CanBeAnded<
        Left,
        Right,
        std::void_t<decltype(std::declval<Left>() && std::declval<Right>())>>
        : std::true_type
    {
    };

    [[maybe_unused]] bool
    IsPositive(int number)
    {
        return number > 0;
    }

    template<typename T>
    constexpr bool kBorrows
        = Matchers::Detail::kBorrowsOperands<std::remove_reference_t<T>>;
} // namespace

TEST_CASE("Matchers bind values without copying them", "[progmasoft][matchers]")
{
    struct Flags
    {
        unsigned ready : 1;
    };
    const Flags flags{ 1 };

    const auto isSet = [](const std::unique_ptr<int> &value) {
        return value != nullptr;
    };
    const auto pointer = std::make_unique<int>(1);
    REQUIRE_THAT(pointer,
                 Matchers::Predicate<std::unique_ptr<int>>(isSet, "is set"));
    REQUIRE_THAT(std::make_unique<int>(2),
                 Matchers::Predicate<std::unique_ptr<int>>(isSet));
    REQUIRE_THAT(+flags.ready, Matchers::WithinAbs(1, 0));

    std::vector<std::unique_ptr<int>> pointers;
    pointers.push_back(std::make_unique<int>(3));
    const std::unique_ptr<int> none;
    REQUIRE_THAT(pointers, !Matchers::Contains(none));
}

TEST_CASE("Ranges are equal only when neither has more",
          "[progmasoft][matchers]")
{
    const std::vector<int> numbers{ 1, 2 };
    const std::vector<int> nothing;

    CHECK_THAT(numbers, Matchers::RangeEquals({ 1, 2 }));
    CHECK_THAT(numbers, !Matchers::RangeEquals({ 1 }));
    CHECK_THAT(numbers, !Matchers::RangeEquals({ 1, 2, 3 }));
    CHECK_THAT(numbers, !Matchers::RangeEquals(nothing));
    CHECK_THAT(nothing, Matchers::RangeEquals(nothing));
    CHECK_THAT(nothing, !Matchers::RangeEquals(numbers));
}

TEST_CASE("Matchers compare signed with unsigned without a warning",
          "[progmasoft][matchers]")
{
    const std::vector<unsigned> numbers{ 1, 2 };

    CHECK_THAT(numbers, Matchers::Contains(1));
    CHECK_THAT(numbers, Matchers::RangeEquals({ 1, 2 }));
    CHECK_THAT(numbers, Matchers::UnorderedRangeEquals({ 2, 1 }));
    CHECK_THAT(
        numbers,
        Matchers::SizeIs(Matchers::Predicate<std::size_t>([](std::size_t size) {
            return size == 2;
        })));
}

TEST_CASE("Only a temporary chain of typed matchers grows",
          "[progmasoft][matchers]")
{
    const auto first = Matchers::StartsWith("a");
    const auto second = Matchers::EndsWith("c");
    auto stored = first && second;

    using Chain = decltype(stored);
    using Part = decltype(first);
    STATIC_REQUIRE(CanBeAnded<Chain &&, const Part &>::value);
    STATIC_REQUIRE(CanBeAnded<const Part &, Chain &&>::value);
    STATIC_REQUIRE_FALSE(CanBeAnded<Chain &, const Part &>::value);
    STATIC_REQUIRE_FALSE(CanBeAnded<const Part &, Chain &>::value);
    STATIC_REQUIRE_FALSE(CanBeAnded<Chain &, Chain &&>::value);

    CHECK_THAT("abc", std::move(stored) && !Matchers::Equals("ac"));
}

TEST_CASE("A stored chain of generic matchers can be extended",
          "[progmasoft][matchers]")
{
    const auto empty = Matchers::IsEmpty();
    const auto two = Matchers::SizeIs(2);
    const auto three = Matchers::Contains(3);
    const auto notEmpty = !empty;
    const auto stored = notEmpty && two;

    const std::vector<int> numbers{ 1, 3 };
    CHECK_THAT(numbers, stored && three);
    CHECK((stored && three).toString()
          == "( not is empty and has size == 2 and contains element 3 )");
}

TEST_CASE("Matchers say whether they only refer to their operands",
          "[progmasoft][matchers]")
{
    const auto typed = Matchers::StartsWith("a");
    const auto generic = Matchers::IsEmpty();

    STATIC_REQUIRE(kBorrows<decltype(typed && typed)>);
    STATIC_REQUIRE(kBorrows<decltype(typed || typed)>);
    STATIC_REQUIRE(kBorrows<decltype(!typed)>);
    STATIC_REQUIRE(kBorrows<decltype(generic && typed)>);
    STATIC_REQUIRE(kBorrows<decltype(generic || generic)>);
    STATIC_REQUIRE(kBorrows<decltype(!generic)>);
    STATIC_REQUIRE_FALSE(kBorrows<decltype(typed)>);
    STATIC_REQUIRE_FALSE(kBorrows<decltype(generic)>);

    const std::vector<int> numbers{ 1 };
    const auto isOne = [](int number) {
        return number == 1;
    };
    STATIC_REQUIRE(kBorrows<decltype(Matchers::AllMatch(typed))>);
    STATIC_REQUIRE(kBorrows<decltype(Matchers::AnyMatch(typed && typed))>);
    STATIC_REQUIRE(kBorrows<decltype(Matchers::Contains(typed))>);
    STATIC_REQUIRE(kBorrows<decltype(Matchers::SizeIs(generic))>);
    STATIC_REQUIRE(kBorrows<decltype(Matchers::MessageMatches(typed))>);
    STATIC_REQUIRE(kBorrows<decltype(Matchers::RangeEquals(numbers))>);
    STATIC_REQUIRE(kBorrows<decltype(Matchers::Predicate<int>(isOne))>);
    STATIC_REQUIRE_FALSE(
        kBorrows<decltype(Matchers::AllMatch(Matchers::StartsWith("a")))>);
    STATIC_REQUIRE_FALSE(kBorrows<decltype(Matchers::Contains(1))>);
    STATIC_REQUIRE_FALSE(
        kBorrows<decltype(Matchers::Predicate<int>(IsPositive))>);
    STATIC_REQUIRE_FALSE(kBorrows<decltype(Matchers::RangeEquals({ 1, 2 }))>);
}

TEST_CASE("A predicate with a name keeps its state", "[progmasoft][matchers]")
{
    struct Below
    {
        int Limit;
        bool
        operator()(int number) const
        {
            return number < Limit;
        }
    };
    Below below{ 1 };
    const auto matcher = Matchers::Predicate<int>(below);
    CHECK_THAT(1, !matcher);
    below.Limit = 2;
    CHECK_THAT(1, matcher);
}

TEST_CASE("Approximate vectors are judged by the size of the actual elements",
          "[progmasoft][matchers]")
{
    // They differ by 9.5: less than a tenth of 100, more than one of 90.5.
    const std::vector<double> actual{ 100.0 };
    const std::vector<double> wanted{ 90.5 };
    CHECK_THAT(actual, Matchers::Approx(wanted).epsilon(0.1));
    CHECK_THAT(wanted, !Matchers::Approx(actual).epsilon(0.1));
}

TEST_CASE("Text is compared at both ends and in the middle",
          "[progmasoft][matchers]")
{
    CHECK_THAT("", Matchers::ContainsSubstring(""));
    CHECK_THAT("", Matchers::StartsWith(""));
    CHECK_THAT("Ab", Matchers::EndsWith("aB", Catch::CaseSensitive::No));
    CHECK_THAT("b", !Matchers::EndsWith("ab"));
    CHECK_THAT("ab", !Matchers::Equals("a"));
    CHECK_THAT("alpha beta gamma", Matchers::ContainsSubstring("beta"));
    CHECK_THAT("alpha beta gamma", !Matchers::ContainsSubstring("Beta"));
    CHECK_THAT("alpha", Matchers::ContainsSubstring(""));
    CHECK_THAT("alpha", Matchers::StartsWith("alp"));
    CHECK_THAT("alpha", !Matchers::StartsWith("Alp"));
    CHECK_THAT("alpha", !Matchers::StartsWith("alphabet"));
    CHECK_THAT("alpha", Matchers::EndsWith("pha"));
    CHECK_THAT("alpha", !Matchers::EndsWith("Pha"));
    CHECK_THAT("alpha", !Matchers::EndsWith("prealpha"));
    CHECK_THAT("alpha", Matchers::Equals("alpha"));
    CHECK_THAT("alpha", !Matchers::Equals("Alpha"));
    CHECK(Matchers::Equals("A", Catch::CaseSensitive::No).toString()
          == "equals: \"A\" (case insensitive)");
}
