// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// Barriers that keep the optimizer from removing or precomputing the work a
/// benchmark measures. They only restrict the compiler: none of them orders
/// memory between threads or flushes a cache.

#include <type_traits>

#if !defined(__GNUC__) && !defined(__clang__)
#    include <atomic>
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#    define CATCH3_INTERNAL_FORCE_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#    define CATCH3_INTERNAL_FORCE_INLINE inline __attribute__((always_inline))
#else
#    define CATCH3_INTERNAL_FORCE_INLINE inline
#endif

// The constraint that names a floating-point register, where there is one.
#if (defined(__GNUC__) || defined(__clang__)) && defined(__SSE2__)
#    define CATCH3_INTERNAL_FLOAT_REGISTER "x"
#elif (defined(__GNUC__) || defined(__clang__)) && defined(__aarch64__)
#    define CATCH3_INTERNAL_FLOAT_REGISTER "w"
#endif

namespace Canonique::Catch3
{
    namespace Detail
    {
#if defined(__GNUC__) || defined(__clang__)
        // Not final: std::conjunction derives from it. It exists so that
        // sizeof is only asked of the types the earlier traits let through.
        template<typename Value>
        struct FitsPointerSize
            : std::bool_constant<sizeof(Value) <= sizeof(void *)>
        {
        };

        /// Whether a value can be handed to the barrier in a general-purpose
        /// register, which costs no store to memory.
        template<typename Value>
        inline constexpr bool kFitsRegister
            = std::conjunction_v<std::disjunction<std::is_integral<Value>,
                                                  std::is_enum<Value>,
                                                  std::is_pointer<Value>>,
                                 std::negation<std::is_volatile<Value>>,
                                 FitsPointerSize<Value>>;

        /// Makes the compiler assume that the object at `address`, and any
        /// other memory it can reach, is read and written here.
        CATCH3_INTERNAL_FORCE_INLINE void
        EscapeAddress(const volatile void *address) noexcept
        {
            // An empty barrier is the only way to say this to GCC and Clang.
            // NOLINTNEXTLINE(portability-no-assembler)
            __asm__ __volatile__("" : : "r"(address) : "memory");
        }

        /// The same pointer, with its origin hidden from the compiler.
        template<typename Object>
        [[nodiscard]] CATCH3_INTERNAL_FORCE_INLINE Object *
        LaunderPointer(Object *pointer) noexcept
        {
            // NOLINTNEXTLINE(portability-no-assembler): see EscapeAddress
            __asm__ __volatile__("" : "+r"(pointer) : : "memory");
            return pointer;
        }

        // The branches differ in the constraints of the assembly, which the
        // check does not compare.
        // NOLINTBEGIN(bugprone-branch-clone)
        template<typename Value>
        CATCH3_INTERNAL_FORCE_INLINE void
        KeepValue(Value &value) noexcept
        {
            using Plain = std::remove_const_t<Value>;
            if constexpr (std::is_function_v<Value>)
            {
                static_cast<void>(LaunderPointer(__builtin_addressof(value)));
            }
            else if constexpr (kFitsRegister<Plain> && std::is_const_v<Value>)
            {
                // NOLINTNEXTLINE(portability-no-assembler): see EscapeAddress
                __asm__ __volatile__("" : : "r"(value) : "memory");
            }
            else if constexpr (kFitsRegister<Plain>)
            {
                // NOLINTNEXTLINE(portability-no-assembler): see EscapeAddress
                __asm__ __volatile__("" : "+r"(value) : : "memory");
            }
#    if defined(CATCH3_INTERNAL_FLOAT_REGISTER)
            else if constexpr ((std::is_same_v<Plain, float>
                                || std::is_same_v<Plain, double>)
                               && std::is_const_v<Value>)
            {
                // NOLINTNEXTLINE(portability-no-assembler): see EscapeAddress
                __asm__ __volatile__(""
                                     :
                                     : CATCH3_INTERNAL_FLOAT_REGISTER(value)
                                     : "memory");
            }
            else if constexpr (std::is_same_v<Plain, float>
                               || std::is_same_v<Plain, double>)
            {
                // NOLINTNEXTLINE(portability-no-assembler): see EscapeAddress
                __asm__ __volatile__(""
                                     : "+" CATCH3_INTERNAL_FLOAT_REGISTER(value)
                                     :
                                     : "memory");
            }
#    endif
            else
            {
                EscapeAddress(__builtin_addressof(value));
            }
        }
        // NOLINTEND(bugprone-branch-clone)

        /// Makes one pass of a measuring loop impossible to remove. It emits
        /// no instruction and, unlike ClobberMemory, leaves memory alone.
        template<typename Counter>
        CATCH3_INTERNAL_FORCE_INLINE void
        KeepIteration(Counter counter) noexcept
        {
            // NOLINTNEXTLINE(portability-no-assembler): see EscapeAddress
            __asm__ __volatile__("" : : "r"(counter));
        }
#else
        // MSVC has no inline assembly on x64 and Arm64. A pointer stored where
        // another thread may read it is one the compiler has to assume is used.
        CATCH3_INTERNAL_FORCE_INLINE void
        EscapeAddress(const volatile void *address) noexcept
        {
            static std::atomic<const volatile void *> sink{ nullptr };
            sink.store(address, std::memory_order_relaxed);
            std::atomic_signal_fence(std::memory_order_seq_cst);
        }

        /// The same pointer, with its origin hidden from the compiler.
        template<typename Object>
        [[nodiscard]] CATCH3_INTERNAL_FORCE_INLINE Object *
        LaunderPointer(Object *pointer) noexcept
        {
            Object *volatile hidden = pointer;
            if constexpr (!std::is_function_v<Object>)
            {
                EscapeAddress(pointer);
            }
            return hidden;
        }

        template<typename Value>
        CATCH3_INTERNAL_FORCE_INLINE void
        KeepValue(Value &value) noexcept
        {
            if constexpr (std::is_function_v<Value>)
            {
                static_cast<void>(LaunderPointer(__builtin_addressof(value)));
            }
            else
            {
                EscapeAddress(__builtin_addressof(value));
            }
        }

        /// Makes one pass of a measuring loop impossible to remove.
        template<typename Counter>
        CATCH3_INTERNAL_FORCE_INLINE void
        KeepIteration(Counter counter) noexcept
        {
            volatile Counter sink = counter;
            static_cast<void>(sink);
        }
#endif
    } // namespace Detail

    /// Make the compiler produce `value`, as if something outside the program
    /// read it. A non-const object is also treated as changed, so later code
    /// cannot rely on what it held before. Accepts lvalues, rvalues and types
    /// that can be neither copied nor moved. A bit-field has to be copied into
    /// a variable first.
    template<typename Value>
    CATCH3_INTERNAL_FORCE_INLINE void
    DoNotOptimize(Value &&value) noexcept
    {
        Detail::KeepValue(value);
    }

    /// Make the compiler finish its pending writes here and read memory again
    /// afterwards. It reaches only objects whose address code outside the
    /// function could know; pass a local to DoNotOptimize to make it one.
    CATCH3_INTERNAL_FORCE_INLINE void
    ClobberMemory() noexcept
    {
#if defined(__GNUC__) || defined(__clang__)
        // NOLINTNEXTLINE(portability-no-assembler): see Detail::EscapeAddress
        __asm__ __volatile__("" : : : "memory");
#else
        std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
    }

    /// Return the object itself, in a way the compiler cannot trace back to
    /// `value`, so that nothing is computed from it at compile time. Use it on
    /// the inputs of the measured work. Nothing is copied.
    template<typename Value>
    [[nodiscard]] CATCH3_INTERNAL_FORCE_INLINE Value &
    Opaque(Value &value) noexcept
    {
        return *Detail::LaunderPointer(__builtin_addressof(value));
    }

    /// Return a temporary as a value the compiler knows nothing about, as in
    /// `Opaque(1000)`. The type has to be movable; keep one that is not in a
    /// variable and pass that.
    template<typename Value,
             std::enable_if_t<!std::is_lvalue_reference_v<Value>, int> = 0>
    [[nodiscard]] CATCH3_INTERNAL_FORCE_INLINE std::remove_const_t<Value>
    Opaque(Value &&value) noexcept(std::is_nothrow_move_constructible_v<Value>)
    {
        std::remove_const_t<Value> hidden(static_cast<Value &&>(value));
        Detail::KeepValue(hidden);
        return hidden;
    }
} // namespace Canonique::Catch3

#undef CATCH3_INTERNAL_FLOAT_REGISTER
#undef CATCH3_INTERNAL_FORCE_INLINE
