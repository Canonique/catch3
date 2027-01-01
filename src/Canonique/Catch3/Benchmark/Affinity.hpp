// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// Keeping a measuring thread on one CPU, so that the scheduler does not move
/// it between caches and between cores of different speeds.

#include <cstdint>
#include <string_view>
#include <thread>
#include <vector>

namespace Canonique::Catch3
{
    /// Whether a thread was pinned, and why not.
    enum class PinStatus : std::uint8_t
    {
        /// The thread was pinned.
        kOk,
        /// This system cannot pin a thread, as macOS cannot.
        kUnsupported,
        /// There is no such CPU, or the thread may not run on it.
        kInvalidCpu,
        /// The system refused.
        kPermissionDenied,
        /// A call into the system failed; the error number says how.
        kSystemError,
    };

    /// The status as a lower-case phrase, such as "no such CPU".
    [[nodiscard]] std::string_view
    PinStatusName(PinStatus status) noexcept;

    namespace Detail
    {
        class AffinitySystem;
    } // namespace Detail

    /// Pins the calling thread to one CPU for the lifetime of the object and
    /// then lets it run where it could before. It changes nothing when it
    /// cannot pin. Destroy it on the thread that made it; elsewhere it changes
    /// nothing. Nested pins end in the reverse order.
    ///
    /// On Linux `cpu` is the number the system gives the CPU. On Windows it is
    /// the number within the processor group of the thread, below 64.
    class CpuPin final
    {
    public:
        /// Pin the calling thread to `cpu`.
        explicit CpuPin(int cpu);

        /// Pin with the given calls into the system, which have to outlive the
        /// object. For tests.
        CpuPin(int cpu, Detail::AffinitySystem &system);

        CpuPin(const CpuPin &) = delete;
        CpuPin &
        operator=(const CpuPin &) = delete;
        CpuPin(CpuPin &&) = delete;
        CpuPin &
        operator=(CpuPin &&) = delete;
        ~CpuPin();

        /// kOk when the thread is pinned, or why it is not.
        [[nodiscard]] PinStatus
        Status() const noexcept
        {
            return status_;
        }

        /// The errno or GetLastError value behind a failure, or 0.
        [[nodiscard]] int
        SystemError() const noexcept
        {
            return systemError_;
        }

    private:
        void
        Pin(int cpu);

        Detail::AffinitySystem *system_;
        std::vector<int> previous_;
        std::thread::id thread_;
        PinStatus status_ = PinStatus::kUnsupported;
        int systemError_ = 0;
    };
} // namespace Canonique::Catch3
