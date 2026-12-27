// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Optimizer.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using Canonique::Catch3::ClobberMemory;
using Canonique::Catch3::DoNotOptimize;
using Canonique::Catch3::Opaque;

namespace
{
    struct Immovable final
    {
        explicit Immovable(int start)
            : value(start)
        {}

        Immovable(const Immovable &) = delete;
        Immovable(Immovable &&) = delete;
        Immovable &
        operator=(const Immovable &) = delete;
        Immovable &
        operator=(Immovable &&) = delete;
        ~Immovable() = default;

        int value;
    };

    struct Wide final
    {
        double values[8];
    };

    enum class Colour
    {
        kRed,
        kGreen,
    };

    int
    Twice(int value)
    {
        return 2 * value;
    }

    static_assert(
        std::is_same_v<decltype(Opaque(std::declval<int &>())), int &>);
    static_assert(
        std::is_same_v<decltype(Opaque(std::declval<const Immovable &>())),
                       const Immovable &>);
    static_assert(std::is_same_v<decltype(Opaque(7)), int>);
    static_assert(std::is_same_v<decltype(Opaque(std::unique_ptr<int>{})),
                                 std::unique_ptr<int>>);
} // namespace

TEST_CASE("DoNotOptimize accepts every kind of value and changes none",
          "[canonique][benchmark][optimizer]")
{
    int integer = 3;
    const int constant = 4;
    bool flag = true;
    char letter = 'q';
    float single = 1.5F;
    double number = 2.5;
    const double fixed = 3.5;
    long double wider = 4.5L;
    Colour colour = Colour::kGreen;
    int *pointer = &integer;
    volatile int shared = 5;
    Wide wide{ { 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0 } };
    int array[3] = { 1, 2, 3 };
    Immovable immovable{ 9 };
    std::string text = "a string that does not fit into a small buffer";

    DoNotOptimize(integer);
    DoNotOptimize(constant);
    DoNotOptimize(flag);
    DoNotOptimize(letter);
    DoNotOptimize(single);
    DoNotOptimize(number);
    DoNotOptimize(fixed);
    DoNotOptimize(wider);
    DoNotOptimize(colour);
    DoNotOptimize(pointer);
    DoNotOptimize(shared);
    DoNotOptimize(wide);
    DoNotOptimize(array);
    DoNotOptimize(immovable);
    DoNotOptimize(text);
    DoNotOptimize(Twice);
    DoNotOptimize(nullptr);
    DoNotOptimize(integer + constant);
    DoNotOptimize(number * fixed);
    DoNotOptimize(Immovable{ 10 });
    DoNotOptimize(std::make_unique<int>(11));
    ClobberMemory();

    CHECK(integer == 3);
    CHECK(flag);
    CHECK(letter == 'q');
    CHECK(single == 1.5F);
    CHECK(number == 2.5);
    CHECK(wider == 4.5L);
    CHECK(colour == Colour::kGreen);
    CHECK(pointer == &integer);
    CHECK(shared == 5);
    CHECK(wide.values[7] == 8.0);
    CHECK(array[2] == 3);
    CHECK(immovable.value == 9);
    CHECK(text == "a string that does not fit into a small buffer");
}

TEST_CASE("Opaque returns the object itself for lvalues",
          "[canonique][benchmark][optimizer]")
{
    int integer = 3;
    const std::vector<int> values{ 1, 2, 3 };
    Immovable immovable{ 4 };

    CHECK(&Opaque(integer) == &integer);
    CHECK(&Opaque(values) == &values);
    CHECK(&Opaque(immovable) == &immovable);
    CHECK(Opaque(Twice)(21) == 42);

    Opaque(integer) = 8;
    CHECK(integer == 8);
}

TEST_CASE("Opaque moves temporaries through",
          "[canonique][benchmark][optimizer]")
{
    auto owned = std::make_unique<int>(5);
    const int *address = owned.get();

    const auto moved = Opaque(std::move(owned));

    CHECK(moved.get() == address);
    // cppcheck-suppress accessMoved
    CHECK(owned == nullptr);
    CHECK(Opaque(17) == 17);
    CHECK(Opaque(0.25) == 0.25);
    CHECK(Opaque(std::string("abc")) == "abc");
}

#if defined(__GNUC__)
TEST_CASE("Opaque values are not constants to the compiler",
          "[canonique][benchmark][optimizer]")
{
    // Meaningful in optimized builds, where the compiler would otherwise know
    // both values.
    const int constant = 1000;

    CHECK_FALSE(__builtin_constant_p(Opaque(1000)));
    CHECK_FALSE(__builtin_constant_p(Opaque(constant)));
}
#endif
