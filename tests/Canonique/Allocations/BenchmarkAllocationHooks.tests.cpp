// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// A program of its own: it replaces operator new and delete.

#include <Canonique/Catch3/Benchmark.hpp>
#include <Canonique/Catch3/Benchmark/AllocationHooks.hpp>
#include <Canonique/Catch3/Benchmark/Allocations.hpp>
#include <Canonique/Catch3/Benchmark/Environment.hpp>
#include <Canonique/Catch3/Benchmark/Optimizer.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <thread>
#include <vector>

CATCH3_DEFINE_ALLOCATION_HOOKS();

#if !CATCH3_INTERNAL_ALLOCATION_HOOKS

TEST_CASE("Where a sanitizer keeps its operators nothing is counted",
          "[canonique][benchmark][allocations]")
{
    CHECK_FALSE(Canonique::Catch3::AllocationHooksInstalled());
    const Canonique::Catch3::AllocationScope scope;
    CHECK_FALSE(scope.Counts().has_value());
}

#else

using Canonique::Catch3::AllocationCounts;
using Canonique::Catch3::AllocationHooksInstalled;
using Canonique::Catch3::AllocationScope;
using Canonique::Catch3::CurrentBuildFacts;
using Canonique::Catch3::DoNotOptimize;
using Canonique::Catch3::Opaque;

namespace
{
    constexpr std::size_t kAlignment = 128;

    struct alignas(kAlignment) Aligned
    {
        char bytes[kAlignment];
    };

    /// What `work` allocates and frees. The counts are taken before any
    /// assertion, which allocates on its own.
    template<typename Work>
    [[nodiscard]] AllocationCounts
    CountOf(Work &&work)
    {
        std::optional<AllocationCounts> counts;
        {
            const AllocationScope scope;
            work();
            counts = scope.Counts();
        }
        return counts.value();
    }

    [[nodiscard]] bool
    IsAligned(const void *pointer)
    {
        return reinterpret_cast<std::uintptr_t>(pointer) % kAlignment == 0;
    }

    [[nodiscard]] std::uint64_t
    Peak(const AllocationCounts &counts)
    {
        return counts.peakLiveBytes.value_or(0);
    }
} // namespace

TEST_CASE("The hooks are found", "[canonique][benchmark][allocations]")
{
    CHECK(AllocationHooksInstalled());
    const AllocationCounts nothing = CountOf([] {
    });
    CHECK(nothing.allocations == 0);
    CHECK(nothing.frees == 0);
    CHECK(nothing.bytes == 0);
    CHECK(nothing.peakLiveBytes == 0);
}

TEST_CASE("A scope counts allocations, frees, bytes and the peak",
          "[canonique][benchmark][allocations]")
{
    const AllocationCounts counts = CountOf([] {
        int *one = new int(1);
        char *many = new char[1000];
        DoNotOptimize(one);
        DoNotOptimize(many);
        delete one;
        delete[] many;
    });

    CHECK(counts.allocations == 2);
    CHECK(counts.frees == 2);
    CHECK(counts.bytes == sizeof(int) + 1000);
    // The allocator may hand out more than was asked.
    CHECK(Peak(counts) >= sizeof(int) + 1000);
    CHECK(Peak(counts) < 2000);
}

TEST_CASE("The peak is the most held at once",
          "[canonique][benchmark][allocations]")
{
    const AllocationCounts counts = CountOf([] {
        for (int round = 0; round < 10; ++round)
        {
            char *block = new char[1000];
            DoNotOptimize(block);
            delete[] block;
        }
    });

    CHECK(counts.allocations == 10);
    CHECK(counts.bytes == 10000);
    CHECK(Peak(counts) >= 1000);
    CHECK(Peak(counts) < 2000);
}

TEST_CASE("Aligned and non-throwing forms are counted",
          "[canonique][benchmark][allocations]")
{
    bool aligned = false;
    const AllocationCounts counts = CountOf([&] {
        auto *one = new Aligned;
        auto *many = new Aligned[3];
        auto *quiet = new (std::nothrow) int(1);
        auto *quietMany = new (std::nothrow) char[64];
        auto *quietAligned = new (std::nothrow) Aligned;
        auto *quietAlignedMany = new (std::nothrow) Aligned[2];
        DoNotOptimize(one);
        DoNotOptimize(many);
        DoNotOptimize(quiet);
        DoNotOptimize(quietMany);
        DoNotOptimize(quietAligned);
        DoNotOptimize(quietAlignedMany);
        aligned = IsAligned(one) && IsAligned(many) && IsAligned(quietAligned)
                  && IsAligned(quietAlignedMany);
        delete one;
        delete[] many;
        delete quiet;
        delete[] quietMany;
        delete quietAligned;
        delete[] quietAlignedMany;
    });

    CHECK(aligned);
    CHECK(counts.allocations == 6);
    CHECK(counts.frees == 6);
    CHECK(counts.bytes == 7 * sizeof(Aligned) + sizeof(int) + 64);
    CHECK(Peak(counts) >= counts.bytes);
}

TEST_CASE("Every form of operator delete is counted",
          "[canonique][benchmark][allocations]")
{
    const std::align_val_t alignment{ kAlignment };
    const AllocationCounts counts = CountOf([&] {
        void *pointer = ::operator new(8);
        ::operator delete(pointer);
        pointer = ::operator new[](8);
        ::operator delete[](pointer);
        pointer = ::operator new(8);
        ::operator delete(pointer, std::size_t{ 8 });
        pointer = ::operator new[](8);
        ::operator delete[](pointer, std::size_t{ 8 });
        pointer = ::operator new(8);
        ::operator delete(pointer, std::nothrow);
        pointer = ::operator new[](8);
        ::operator delete[](pointer, std::nothrow);
        pointer = ::operator new(8, alignment);
        ::operator delete(pointer, alignment);
        pointer = ::operator new[](8, alignment);
        ::operator delete[](pointer, alignment);
        pointer = ::operator new(8, alignment);
        ::operator delete(pointer, std::size_t{ 8 }, alignment);
        pointer = ::operator new[](8, alignment);
        ::operator delete[](pointer, std::size_t{ 8 }, alignment);
        pointer = ::operator new(8, alignment);
        ::operator delete(pointer, alignment, std::nothrow);
        pointer = ::operator new[](8, alignment);
        ::operator delete[](pointer, alignment, std::nothrow);
    });

    CHECK(counts.allocations == 12);
    CHECK(counts.frees == 12);
    CHECK(counts.bytes == 96);
}

TEST_CASE("A null pointer is not a free and no bytes are still an allocation",
          "[canonique][benchmark][allocations]")
{
    bool distinct = false;
    const AllocationCounts counts = CountOf([&] {
        ::operator delete(nullptr);
        ::operator delete[](nullptr);
        ::operator delete(nullptr, std::align_val_t{ kAlignment });
        void *first = ::operator new(0);
        void *second = ::operator new(0);
        distinct = first != nullptr && second != nullptr && first != second;
        ::operator delete(first);
        ::operator delete(second);
    });

    CHECK(distinct);
    CHECK(counts.allocations == 2);
    CHECK(counts.frees == 2);
    CHECK(counts.bytes == 0);
}

TEST_CASE("Nested scopes each count their own time",
          "[canonique][benchmark][allocations]")
{
    std::optional<AllocationCounts> inner;
    std::optional<AllocationCounts> outer;
    std::optional<AllocationCounts> meanwhile;
    {
        const AllocationScope outside;
        char *large = new char[4000];
        DoNotOptimize(large);
        delete[] large;
        {
            const AllocationScope inside;
            char *small = new char[100];
            DoNotOptimize(small);
            delete[] small;
            inner = inside.Counts();
            meanwhile = outside.Counts();
        }
        outer = outside.Counts();
    }
    REQUIRE(inner.has_value());
    REQUIRE(outer.has_value());

    CHECK(inner->allocations == 1);
    CHECK(inner->bytes == 100);
    CHECK(Peak(*inner) < 1000);
    // The inner scope neither hides the earlier peak nor loses its own calls.
    CHECK(outer->allocations == 2);
    CHECK(outer->bytes == 4100);
    CHECK(Peak(*outer) >= 4000);
    // The peak belongs to the inner scope as long as that is open.
    REQUIRE(meanwhile.has_value());
    CHECK(meanwhile->allocations == 2);
    CHECK_FALSE(meanwhile->peakLiveBytes.has_value());
}

TEST_CASE("What was allocated before a scope is only freed in it",
          "[canonique][benchmark][allocations]")
{
    char *early = new char[500];
    DoNotOptimize(early);

    const AllocationCounts counts = CountOf([&] {
        delete[] early;
    });

    CHECK(counts.allocations == 0);
    CHECK(counts.frees == 1);
    CHECK(counts.peakLiveBytes == 0);
}

TEST_CASE("Each thread counts its own calls",
          "[canonique][benchmark][allocations]")
{
    std::atomic<char *> handedOver{ nullptr };
    std::atomic<bool> freed{ false };
    std::optional<AllocationCounts> there;
    std::optional<AllocationCounts> here;
    std::optional<AllocationCounts> foreign;

    std::atomic<const AllocationScope *> published{ nullptr };
    // Made outside the scope, since starting a thread allocates.
    std::thread worker([&] {
        char *block = nullptr;
        while ((block = handedOver.load()) == nullptr)
        {
            std::this_thread::yield();
        }
        foreign = published.load()->Counts();
        {
            const AllocationScope scope;
            delete[] block;
            there = scope.Counts();
        }
        freed.store(true);
    });
    {
        const AllocationScope scope;
        published.store(&scope);
        char *block = new char[4096];
        DoNotOptimize(block);
        handedOver.store(block);
        while (!freed.load())
        {
            std::this_thread::yield();
        }
        here = scope.Counts();
    }
    worker.join();
    REQUIRE(here.has_value());
    REQUIRE(there.has_value());

    // The block stays live where it was allocated.
    CHECK(here->allocations == 1);
    CHECK(here->frees == 0);
    CHECK(here->bytes == 4096);
    CHECK(Peak(*here) >= 4096);
    CHECK(there->allocations == 0);
    CHECK(there->frees == 1);
    CHECK(there->peakLiveBytes == 0);
    // A scope says nothing on a thread that is not its own.
    CHECK_FALSE(foreign.has_value());
}

TEST_CASE("Counting is unchanged for a standard container",
          "[canonique][benchmark][allocations]")
{
    const AllocationCounts counts = CountOf([] {
        std::vector<int> values(Opaque(std::size_t{ 1000 }), 1);
        DoNotOptimize(values.data());
    });

#    if defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL > 0
    // The debug library of MSVC allocates a few bytes more for each container,
    // to check its iterators.
    CHECK(counts.allocations == 2);
    CHECK(counts.bytes > 1000 * sizeof(int));
#    else
    CHECK(counts.allocations == 1);
    CHECK(counts.bytes == 1000 * sizeof(int));
#    endif
    CHECK(counts.frees == counts.allocations);
}

namespace
{
    int handlerCalls = 0;

    void
    GiveUp()
    {
        ++handlerCalls;
        std::set_new_handler(nullptr);
    }

    void
    ThrowBadAlloc()
    {
        throw std::bad_alloc();
    }
} // namespace

TEST_CASE("Without memory the new handler is asked and then new fails",
          "[canonique][benchmark][allocations]")
{
    const auto build = CurrentBuildFacts();
    if (build.addressSanitizer.value_or(false)
        || build.threadSanitizer.value_or(false)
        || build.memorySanitizer.value_or(false))
    {
        SKIP("the sanitizer ends the program on a request this large");
    }
    const std::size_t tooMuch
        = Opaque(std::numeric_limits<std::size_t>::max() / 2);
    const std::align_val_t alignment{ kAlignment };
    handlerCalls = 0;

    std::set_new_handler(&GiveUp);
    CHECK_THROWS_AS(::operator new(tooMuch), std::bad_alloc);
    CHECK(handlerCalls == 1);
    CHECK_THROWS_AS(::operator new(tooMuch, alignment), std::bad_alloc);
    CHECK(::operator new(tooMuch, std::nothrow) == nullptr);
    CHECK(::operator new[](tooMuch, alignment, std::nothrow) == nullptr);

    // A handler may also throw, which the non-throwing form turns into null.
    std::set_new_handler(&ThrowBadAlloc);
    CHECK_THROWS_AS(::operator new(tooMuch), std::bad_alloc);
    CHECK(::operator new(tooMuch, std::nothrow) == nullptr);
    std::set_new_handler(nullptr);
}

namespace
{
    /// An allocating setup, one allocation of an int by each call of the work
    /// and an allocating teardown.
    void
    AllocateOnce(Canonique::Catch3::BenchMeter &meter)
    {
        meter.measure(
            [] {
                return std::vector<int>(8, 0);
            },
            [](std::vector<int> &) {
                int *one = new int(1);
                DoNotOptimize(one);
                delete one;
            },
            [](std::vector<int> &state) {
                state.assign(64, 1);
            });
    }
} // namespace

TEST_CASE("A benchmark counts the allocations of the work alone",
          "[canonique][benchmark][allocations][budget]")
{
    const auto report = Canonique::Catch3::Bench("one int")
                            .epochs(3)
                            .iterations(10)
                            .trackAllocations()
                            .threads({ 1, 2 })
                            .run(AllocateOnce);

    REQUIRE(report.cells.size() == 2);
    for (const auto &cell : report.cells)
    {
        const auto &result = cell.results.at(0);
        REQUIRE(result.allocations.has_value());
        CHECK(result.allocations->allocations == 30 * *cell.threads);
        CHECK(result.allocations->allocationsPerIteration == 1.0);
        CHECK(result.allocations->freesPerIteration == 1.0);
        CHECK(result.allocations->bytesPerIteration == sizeof(int));
        CHECK(result.allocations->peakLiveBytes.value_or(0) >= sizeof(int));
        CHECK(result.allocationsReason.empty());
    }
}

TEST_CASE("Work that does not allocate keeps its budget",
          "[canonique][benchmark][allocations][budget]")
{
    const auto report = Canonique::Catch3::BenchGroup("no allocation")
                            .epochs(2)
                            .iterations(10)
                            .expectZeroAllocations()
                            .baseline("nothing",
                                      [] {
                                      })
                            .candidate("a sum",
                                       [] {
                                           return Opaque(1) + Opaque(2);
                                       })
                            .run();

    CHECK(report.Passed());
    CHECK(report.cells.at(0).results.at(1).budgets.at(0).actual == 0.0);
}

// The broken budget fails the test case, as it should.
TEST_CASE("Work that allocates breaks a budget of no allocation",
          "[canonique][benchmark][allocations][budget][!shouldfail]")
{
    Canonique::Catch3::Bench("one int")
        .epochs(1)
        .iterations(1)
        .expectZeroAllocations()
        .run(AllocateOnce);
}

#endif
