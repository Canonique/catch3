// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The counting behind AllocationScope. Nothing here replaces operator new; the
// macro of AllocationHooks.hpp does that in the program that asks. This file
// is linked only into a program that uses one of the two.

#include <Canonique/Catch3/Benchmark/AllocationHooks.hpp>
#include <Canonique/Catch3/Benchmark/Allocations.hpp>

#if defined(__APPLE__)
#    include <malloc/malloc.h>
#elif defined(__FreeBSD__)
#    include <malloc_np.h>
#elif defined(_WIN32) || defined(__linux__)
#    include <malloc.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <optional>

#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
#    define CATCH3_INTERNAL_BENCHMARK_EXCEPTIONS
#endif

namespace Canonique::Catch3
{
    namespace Detail
    {
        /// The totals of one thread. Trivial, so that it exists from the start
        /// of a thread to its end and reaching it allocates nothing.
        struct ThreadAllocations final
        {
            std::uint64_t allocations;
            std::uint64_t frees;
            std::uint64_t bytes;
            /// Allocated minus freed, and the highest that was since the
            /// innermost scope began.
            std::int64_t liveBytes;
            std::int64_t peakBytes;
            /// Open scopes. Without one nothing is counted.
            std::uint32_t scopes;
        };
    } // namespace Detail

    namespace
    {
        thread_local Detail::ThreadAllocations threadAllocations{};

        /// Set by the first call of the hooks.
        std::atomic<bool> hooksCalled{ false };

#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)                \
    || defined(__FreeBSD__)
        constexpr bool kKnowsBlockSizes = true;
#else
        constexpr bool kKnowsBlockSizes = false;
#endif

        /// The bytes the allocator holds for a block, which is the same when
        /// it is allocated and freed. An alignment of 0 means none was asked.
        [[nodiscard]] std::size_t
        BlockSize(void *pointer,
                  [[maybe_unused]] std::size_t alignment) noexcept
        {
#if defined(_WIN32)
            return alignment == 0 ? _msize(pointer)
                                  : _aligned_msize(pointer, alignment, 0);
#elif defined(__APPLE__)
            return malloc_size(pointer);
#elif defined(__linux__) || defined(__FreeBSD__)
            return malloc_usable_size(pointer);
#else
            static_cast<void>(pointer);
            return 0;
#endif
        }

        /// One call of the C library; null when it has no memory.
        [[nodiscard]] void *
        RawAllocate(std::size_t size, std::size_t alignment) noexcept
        {
            // Every allocation of operator new has an address of its own, also
            // one of no bytes.
            const std::size_t bytes = std::max<std::size_t>(size, 1);
            if (alignment == 0)
            {
                // NOLINTNEXTLINE(bugprone-unhandled-exception-at-new)
                return std::malloc(bytes);
            }
#if defined(_WIN32)
            return _aligned_malloc(bytes, alignment);
#else
            void *pointer = nullptr;
            // posix_memalign refuses an alignment below that of a pointer.
            const std::size_t accepted = std::max(alignment, sizeof(void *));
            return posix_memalign(&pointer, accepted, bytes) == 0 ? pointer
                                                                  : nullptr;
#endif
        }

        void
        CountAllocation(void *pointer,
                        std::size_t size,
                        std::size_t alignment) noexcept
        {
            Detail::ThreadAllocations &totals = threadAllocations;
            if (totals.scopes == 0)
            {
                return;
            }
            ++totals.allocations;
            totals.bytes += size;
            totals.liveBytes
                += static_cast<std::int64_t>(BlockSize(pointer, alignment));
            totals.peakBytes = std::max(totals.peakBytes, totals.liveBytes);
        }

        void
        CountFree(void *pointer, std::size_t alignment) noexcept
        {
            Detail::ThreadAllocations &totals = threadAllocations;
            if (pointer == nullptr || totals.scopes == 0)
            {
                return;
            }
            ++totals.frees;
            totals.liveBytes
                -= static_cast<std::int64_t>(BlockSize(pointer, alignment));
        }

        /// Null when there is no memory and no new handler to make some.
        [[nodiscard]] void *
        Allocate(std::size_t size, std::size_t alignment)
        {
            if (!hooksCalled.load(std::memory_order_relaxed))
            {
                hooksCalled.store(true, std::memory_order_relaxed);
            }
            for (;;)
            {
                void *const pointer = RawAllocate(size, alignment);
                if (pointer != nullptr)
                {
                    CountAllocation(pointer, size, alignment);
                    return pointer;
                }
                const std::new_handler handler = std::get_new_handler();
                if (handler == nullptr)
                {
                    return nullptr;
                }
                handler();
            }
        }

        [[nodiscard]] void *
        AllocateOrFail(std::size_t size, std::size_t alignment)
        {
            void *const pointer = Allocate(size, alignment);
            if (pointer == nullptr)
            {
#if defined(CATCH3_INTERNAL_BENCHMARK_EXCEPTIONS)
                throw std::bad_alloc();
#else
                std::abort();
#endif
            }
            return pointer;
        }

        [[nodiscard]] void *
        AllocateOrNull(std::size_t size, std::size_t alignment) noexcept
        {
#if defined(CATCH3_INTERNAL_BENCHMARK_EXCEPTIONS)
            // A new handler may throw std::bad_alloc.
            try
            {
                return Allocate(size, alignment);
            }
            catch (...)
            {
                return nullptr;
            }
#else
            return Allocate(size, alignment);
#endif
        }
    } // namespace

    namespace Detail
    {
        void *
        AllocateCounted(std::size_t size)
        {
            return AllocateOrFail(size, 0);
        }

        void *
        AllocateCounted(std::size_t size, std::align_val_t alignment)
        {
            return AllocateOrFail(size, static_cast<std::size_t>(alignment));
        }

        void *
        AllocateCountedNoThrow(std::size_t size) noexcept
        {
            return AllocateOrNull(size, 0);
        }

        void *
        AllocateCountedNoThrow(std::size_t size,
                               std::align_val_t alignment) noexcept
        {
            return AllocateOrNull(size, static_cast<std::size_t>(alignment));
        }

        void
        FreeCounted(void *pointer) noexcept
        {
            CountFree(pointer, 0);
            std::free(pointer);
        }

        void
        FreeCounted(void *pointer, std::align_val_t alignment) noexcept
        {
            CountFree(pointer, static_cast<std::size_t>(alignment));
#if defined(_WIN32)
            _aligned_free(pointer);
#else
            std::free(pointer);
#endif
        }
    } // namespace Detail

    bool
    AllocationHooksInstalled() noexcept
    {
        if (!hooksCalled.load(std::memory_order_relaxed))
        {
            // The compiler may not remove a direct call of operator new with
            // its delete, so this reaches the hooks when there are any.
            ::operator delete(::operator new(1, std::nothrow));
        }
        return hooksCalled.load(std::memory_order_relaxed);
    }

    AllocationScope::AllocationScope() noexcept
    {
        static_cast<void>(AllocationHooksInstalled());
        Detail::ThreadAllocations &totals = threadAllocations;
        ++totals.scopes;
        mark_.thread = &totals;
        mark_.depth = totals.scopes;
        mark_.allocations = totals.allocations;
        mark_.frees = totals.frees;
        mark_.bytes = totals.bytes;
        mark_.liveBytes = totals.liveBytes;
        mark_.outerPeakBytes = totals.peakBytes;
        totals.peakBytes = totals.liveBytes;
    }

    AllocationScope::~AllocationScope()
    {
        Detail::ThreadAllocations &totals = threadAllocations;
        if (mark_.thread == &totals)
        {
            totals.peakBytes = std::max(totals.peakBytes, mark_.outerPeakBytes);
            --totals.scopes;
        }
    }

    std::optional<AllocationCounts>
    AllocationScope::Counts() const noexcept
    {
        const Detail::ThreadAllocations &totals = threadAllocations;
        if (mark_.thread != &totals
            || !hooksCalled.load(std::memory_order_relaxed))
        {
            return std::nullopt;
        }
        AllocationCounts counts;
        counts.allocations = totals.allocations - mark_.allocations;
        counts.frees = totals.frees - mark_.frees;
        counts.bytes = totals.bytes - mark_.bytes;
        // While a scope inside this one is open, the peak is the one since that
        // scope began.
        if (kKnowsBlockSizes && totals.scopes == mark_.depth)
        {
            counts.peakLiveBytes = static_cast<std::uint64_t>(
                totals.peakBytes - mark_.liveBytes);
        }
        return counts;
    }
} // namespace Canonique::Catch3
