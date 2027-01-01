// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// The counting operator new and delete of AllocationScope. A program that
/// wants its allocations counted includes this header and writes
///
///     CATCH3_DEFINE_ALLOCATION_HOOKS();
///
/// at global scope in exactly one source file. That replaces every form of the
/// global operator new and delete of the program. Do not use it in a program
/// that replaces them itself. Under the address sanitizer it replaces the
/// sanitizer's operators, which then no longer report a new freed with the
/// wrong delete.
///
/// The thread and memory sanitizers of Clang do not let a program replace
/// their operators. There the macro defines nothing, and nothing is counted.

#include <cstddef>
#include <new>

namespace Canonique::Catch3::Detail
{
    /// operator new: allocate, ask the new handler for memory as often as
    /// there is one, then throw std::bad_alloc, or abort without exceptions.
    [[nodiscard]] void *
    AllocateCounted(std::size_t size);

    /// operator new for an alignment.
    [[nodiscard]] void *
    AllocateCounted(std::size_t size, std::align_val_t alignment);

    /// operator new that returns null instead of throwing.
    [[nodiscard]] void *
    AllocateCountedNoThrow(std::size_t size) noexcept;

    /// operator new for an alignment that returns null instead of throwing.
    [[nodiscard]] void *
    AllocateCountedNoThrow(std::size_t size,
                           std::align_val_t alignment) noexcept;

    /// operator delete.
    void
    FreeCounted(void *pointer) noexcept;

    /// operator delete for an alignment.
    void
    FreeCounted(void *pointer, std::align_val_t alignment) noexcept;
} // namespace Canonique::Catch3::Detail

/// Whether CATCH3_DEFINE_ALLOCATION_HOOKS can define anything in this build.
#define CATCH3_INTERNAL_ALLOCATION_HOOKS 1
#if defined(__has_feature)
#    if __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#        undef CATCH3_INTERNAL_ALLOCATION_HOOKS
#        define CATCH3_INTERNAL_ALLOCATION_HOOKS 0
#    endif
#endif

#if CATCH3_INTERNAL_ALLOCATION_HOOKS
/// Define the counting operator new and delete. Use it once in a program, at
/// global scope.
#    define CATCH3_DEFINE_ALLOCATION_HOOKS()                                   \
        void *operator new(std::size_t size)                                   \
        {                                                                      \
            return ::Canonique::Catch3::Detail::AllocateCounted(size);         \
        }                                                                      \
        void *operator new[](std::size_t size)                                 \
        {                                                                      \
            return ::Canonique::Catch3::Detail::AllocateCounted(size);         \
        }                                                                      \
        void *operator new(std::size_t size, std::align_val_t alignment)       \
        {                                                                      \
            return ::Canonique::Catch3::Detail::AllocateCounted(size,          \
                                                                alignment);    \
        }                                                                      \
        void *operator new[](std::size_t size, std::align_val_t alignment)     \
        {                                                                      \
            return ::Canonique::Catch3::Detail::AllocateCounted(size,          \
                                                                alignment);    \
        }                                                                      \
        void *operator new(std::size_t size, const std::nothrow_t &) noexcept  \
        {                                                                      \
            return ::Canonique::Catch3::Detail::AllocateCountedNoThrow(size);  \
        }                                                                      \
        void *operator new[](std::size_t size,                                 \
                             const std::nothrow_t &) noexcept                  \
        {                                                                      \
            return ::Canonique::Catch3::Detail::AllocateCountedNoThrow(size);  \
        }                                                                      \
        void *operator new(std::size_t size,                                   \
                           std::align_val_t alignment,                         \
                           const std::nothrow_t &) noexcept                    \
        {                                                                      \
            return ::Canonique::Catch3::Detail::AllocateCountedNoThrow(        \
                size,                                                          \
                alignment);                                                    \
        }                                                                      \
        void *operator new[](std::size_t size,                                 \
                             std::align_val_t alignment,                       \
                             const std::nothrow_t &) noexcept                  \
        {                                                                      \
            return ::Canonique::Catch3::Detail::AllocateCountedNoThrow(        \
                size,                                                          \
                alignment);                                                    \
        }                                                                      \
        void operator delete(void *pointer) noexcept                           \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer);                 \
        }                                                                      \
        void operator delete[](void *pointer) noexcept                         \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer);                 \
        }                                                                      \
        void operator delete(void *pointer, std::size_t) noexcept              \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer);                 \
        }                                                                      \
        void operator delete[](void *pointer, std::size_t) noexcept            \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer);                 \
        }                                                                      \
        void operator delete(void *pointer,                                    \
                             std::align_val_t alignment) noexcept              \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer, alignment);      \
        }                                                                      \
        void operator delete[](void *pointer,                                  \
                               std::align_val_t alignment) noexcept            \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer, alignment);      \
        }                                                                      \
        void operator delete(void *pointer,                                    \
                             std::size_t,                                      \
                             std::align_val_t alignment) noexcept              \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer, alignment);      \
        }                                                                      \
        void operator delete[](void *pointer,                                  \
                               std::size_t,                                    \
                               std::align_val_t alignment) noexcept            \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer, alignment);      \
        }                                                                      \
        void operator delete(void *pointer, const std::nothrow_t &) noexcept   \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer);                 \
        }                                                                      \
        void operator delete[](void *pointer, const std::nothrow_t &) noexcept \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer);                 \
        }                                                                      \
        void operator delete(void *pointer,                                    \
                             std::align_val_t alignment,                       \
                             const std::nothrow_t &) noexcept                  \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer, alignment);      \
        }                                                                      \
        void operator delete[](void *pointer,                                  \
                               std::align_val_t alignment,                     \
                               const std::nothrow_t &) noexcept                \
        {                                                                      \
            ::Canonique::Catch3::Detail::FreeCounted(pointer, alignment);      \
        }                                                                      \
        static_assert(true, "a semicolon follows the macro")
#else
#    define CATCH3_DEFINE_ALLOCATION_HOOKS()                                   \
        static_assert(true, "a semicolon follows the macro")
#endif
