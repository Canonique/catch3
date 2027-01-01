// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// Pinning from the documented interfaces: sched_setaffinity(2) on Linux,
// SetThreadAffinityMask and GetThreadGroupAffinity on Windows. macOS offers
// no way to keep a thread on one CPU.

#include "BenchmarkSystem.hpp"

#if defined(_WIN32)
#    if !defined(NOMINMAX)
#        define NOMINMAX
#    endif
#    if !defined(WIN32_LEAN_AND_MEAN)
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
#elif defined(__linux__)
#    include <sched.h>
#endif

#include <Canonique/Catch3/Benchmark/Affinity.hpp>
#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <new>
#include <string_view>
#include <thread>
#include <vector>

namespace Canonique::Catch3
{
    namespace Detail
    {
        namespace
        {
#if defined(_WIN32)
            [[nodiscard]] AffinityResult
            LastAffinityError() noexcept
            {
                const DWORD error = GetLastError();
                PinStatus status = PinStatus::kSystemError;
                if (error == ERROR_ACCESS_DENIED)
                {
                    status = PinStatus::kPermissionDenied;
                }
                else if (error == ERROR_INVALID_PARAMETER)
                {
                    status = PinStatus::kInvalidCpu;
                }
                return { status, static_cast<int>(error) };
            }

            /// The CPUs of the processor group the thread is in.
            class WindowsAffinity final: public AffinitySystem
            {
            public:
                [[nodiscard]] AffinityResult
                ReadCpus(std::vector<int> &cpus) override
                {
                    GROUP_AFFINITY affinity{};
                    if (GetThreadGroupAffinity(GetCurrentThread(), &affinity)
                        == 0)
                    {
                        return LastAffinityError();
                    }
                    cpus.clear();
                    for (std::size_t cpu = 0; cpu < kMaskBits; ++cpu)
                    {
                        if ((affinity.Mask & (KAFFINITY{ 1 } << cpu)) != 0)
                        {
                            cpus.push_back(static_cast<int>(cpu));
                        }
                    }
                    return {};
                }

                [[nodiscard]] AffinityResult
                WriteCpus(const std::vector<int> &cpus) override
                {
                    DWORD_PTR mask = 0;
                    for (const int cpu : cpus)
                    {
                        if (cpu < 0
                            || static_cast<std::size_t>(cpu) >= kMaskBits)
                        {
                            return { PinStatus::kInvalidCpu, 0 };
                        }
                        mask |= DWORD_PTR{ 1 } << static_cast<unsigned>(cpu);
                    }
                    if (SetThreadAffinityMask(GetCurrentThread(), mask) == 0)
                    {
                        return LastAffinityError();
                    }
                    return {};
                }

            private:
                static constexpr std::size_t kMaskBits
                    = sizeof(DWORD_PTR) * CHAR_BIT;
            };

            using PlatformAffinity = WindowsAffinity;
#elif defined(__linux__)
            [[nodiscard]] AffinityResult
            AffinityError(int error) noexcept
            {
                PinStatus status = PinStatus::kSystemError;
                if (error == EPERM || error == EACCES)
                {
                    status = PinStatus::kPermissionDenied;
                }
                else if (error == EINVAL)
                {
                    // No CPU of the set is one the thread may run on.
                    status = PinStatus::kInvalidCpu;
                }
                else if (error == ENOSYS)
                {
                    status = PinStatus::kUnsupported;
                }
                return { status, error };
            }

            /// Sets of CPUs sized at run time, since a machine may have more
            /// than the fixed set of the C library holds.
            class CpuSet final
            {
            public:
                explicit CpuSet(std::size_t cpus)
                    : words_((CPU_ALLOC_SIZE(cpus) + sizeof(cpu_set_t) - 1U)
                             / sizeof(cpu_set_t))
                {
                    CPU_ZERO_S(Size(), Get());
                }

                [[nodiscard]] cpu_set_t *
                Get() noexcept
                {
                    return words_.data();
                }

                /// In bytes, as the system calls want it.
                [[nodiscard]] std::size_t
                Size() const noexcept
                {
                    return words_.size() * sizeof(cpu_set_t);
                }

            private:
                std::vector<cpu_set_t> words_;
            };

            /// Far more CPUs than any system has.
            constexpr std::size_t kMostCpus = std::size_t{ 1 } << 20U;

            class LinuxAffinity final: public AffinitySystem
            {
            public:
                [[nodiscard]] AffinityResult
                ReadCpus(std::vector<int> &cpus) override
                {
                    for (std::size_t count = CPU_SETSIZE;; count *= 2U)
                    {
                        CpuSet set(count);
                        if (sched_getaffinity(0, set.Size(), set.Get()) == 0)
                        {
                            cpus.clear();
                            for (std::size_t cpu = 0;
                                 cpu < set.Size() * CHAR_BIT;
                                 ++cpu)
                            {
                                if (CPU_ISSET_S(cpu, set.Size(), set.Get()))
                                {
                                    cpus.push_back(static_cast<int>(cpu));
                                }
                            }
                            return {};
                        }
                        // EINVAL means that the system has more CPUs than the
                        // set.
                        if (errno != EINVAL || count >= kMostCpus)
                        {
                            return AffinityError(errno);
                        }
                    }
                }

                [[nodiscard]] AffinityResult
                WriteCpus(const std::vector<int> &cpus) override
                {
                    std::size_t count = CPU_SETSIZE;
                    for (const int cpu : cpus)
                    {
                        if (cpu < 0
                            || static_cast<std::size_t>(cpu) >= kMostCpus)
                        {
                            return { PinStatus::kInvalidCpu, 0 };
                        }
                        count = std::max(count,
                                         static_cast<std::size_t>(cpu) + 1U);
                    }
                    CpuSet set(count);
                    for (const int cpu : cpus)
                    {
                        CPU_SET_S(static_cast<std::size_t>(cpu),
                                  set.Size(),
                                  set.Get());
                    }
                    if (sched_setaffinity(0, set.Size(), set.Get()) != 0)
                    {
                        return AffinityError(errno);
                    }
                    return {};
                }
            };

            using PlatformAffinity = LinuxAffinity;
#else
            class NoAffinity final: public AffinitySystem
            {
            public:
                [[nodiscard]] AffinityResult
                ReadCpus(std::vector<int> & /*cpus*/) override
                {
                    return { PinStatus::kUnsupported, 0 };
                }

                [[nodiscard]] AffinityResult
                WriteCpus(const std::vector<int> & /*cpus*/) override
                {
                    return { PinStatus::kUnsupported, 0 };
                }
            };

            using PlatformAffinity = NoAffinity;
#endif
        } // namespace

        AffinitySystem::~AffinitySystem() = default;

        AffinitySystem &
        SystemAffinity() noexcept
        {
            // Never destroyed, so that a pin in a static object can still
            // end.
            using Storage = std::array<std::byte, sizeof(PlatformAffinity)>;
            alignas(PlatformAffinity) static Storage storage;
            static auto *const system
                = ::new (static_cast<void *>(storage.data())) PlatformAffinity;
            return *system;
        }
    } // namespace Detail

    std::string_view
    PinStatusName(PinStatus status) noexcept
    {
        switch (status)
        {
            case PinStatus::kOk:
                return "ok";
            case PinStatus::kUnsupported:
                return "not supported on this system";
            case PinStatus::kInvalidCpu:
                return "no such CPU";
            case PinStatus::kPermissionDenied:
                return "permission denied";
            case PinStatus::kSystemError:
                return "system error";
        }
        return "unknown status";
    }

    CpuPin::CpuPin(int cpu)
        : system_(&Detail::SystemAffinity())
    {
        Pin(cpu);
    }

    CpuPin::CpuPin(int cpu, Detail::AffinitySystem &system)
        : system_(&system)
    {
        Pin(cpu);
    }

    void
    CpuPin::Pin(int cpu)
    {
        thread_ = std::this_thread::get_id();
        std::vector<int> previous;
        // Without the CPUs it may run on now, the pin could not be undone.
        Detail::AffinityResult result = system_->ReadCpus(previous);
        if (result.status == PinStatus::kOk)
        {
            // The system knows which CPUs the thread may be given.
            result = cpu < 0
                         ? Detail::AffinityResult{ PinStatus::kInvalidCpu, 0 }
                         : system_->WriteCpus({ cpu });
        }
        status_ = result.status;
        systemError_ = result.systemError;
        if (status_ == PinStatus::kOk)
        {
            previous_ = std::move(previous);
        }
    }

    CpuPin::~CpuPin()
    {
        if (status_ == PinStatus::kOk && std::this_thread::get_id() == thread_)
        {
            // There is nothing to do about a failure: the scope has ended.
            static_cast<void>(system_->WriteCpus(previous_));
        }
    }
} // namespace Canonique::Catch3
