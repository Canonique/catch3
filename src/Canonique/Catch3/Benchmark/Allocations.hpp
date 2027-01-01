// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// Counting the allocations of one thread inside a scope. Allocations are seen
/// only by a program that replaces the global operator new and delete, which
/// AllocationHooks.hpp does on request. Nothing else changes for a program
/// that does not ask.

#include <cstdint>
#include <optional>

namespace Canonique::Catch3
{
    /// What one thread allocated and freed with operator new and delete inside
    /// a scope.
    struct AllocationCounts final
    {
        /// Calls of operator new that returned memory.
        std::uint64_t allocations = 0;
        /// Calls of operator delete with a pointer that is not null.
        std::uint64_t frees = 0;
        /// The sum of the sizes asked for.
        std::uint64_t bytes = 0;
        /// The most memory held at one time: allocated minus freed by this
        /// thread since the scope began, in the sizes the allocator handed
        /// out, which may exceed the sizes asked for. Nothing when the
        /// allocator cannot tell the size of a block, and nothing while a
        /// scope inside this one is open, which has the peak to itself.
        std::optional<std::uint64_t> peakLiveBytes;
    };

    /// Whether the operator new and delete of this program are the counting
    /// ones. It may allocate once to find out.
    [[nodiscard]] bool
    AllocationHooksInstalled() noexcept;

    namespace Detail
    {
        struct ThreadAllocations;

        /// The totals of a thread when a scope began.
        struct AllocationMark final
        {
            const ThreadAllocations *thread = nullptr;
            std::uint64_t allocations = 0;
            std::uint64_t frees = 0;
            std::uint64_t bytes = 0;
            std::int64_t liveBytes = 0;
            std::int64_t outerPeakBytes = 0;
            /// How many scopes were open with this one.
            std::uint32_t depth = 0;
        };
    } // namespace Detail

    /// Counts what the calling thread allocates and frees while the object
    /// lives. Scopes may nest and end in the reverse order. Each thread counts
    /// its own calls: memory freed by another thread is a free there, and
    /// stays live here.
    ///
    /// The compiler may remove a new whose result is not used, together with
    /// its delete. Pass the pointer to DoNotOptimize to count it.
    class AllocationScope final
    {
    public:
        AllocationScope() noexcept;
        AllocationScope(const AllocationScope &) = delete;
        AllocationScope &
        operator=(const AllocationScope &) = delete;
        AllocationScope(AllocationScope &&) = delete;
        AllocationScope &
        operator=(AllocationScope &&) = delete;
        ~AllocationScope();

        /// What the thread did since the scope began. Nothing when the program
        /// has no counting operator new, which is not the same as no
        /// allocation, and nothing on another thread.
        [[nodiscard]] std::optional<AllocationCounts>
        Counts() const noexcept;

    private:
        Detail::AllocationMark mark_;
    };
} // namespace Canonique::Catch3
