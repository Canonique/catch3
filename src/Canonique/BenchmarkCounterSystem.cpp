// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The counters of each system, from its documented interfaces: perf_event_open
// (2), getrusage(2) and clock_gettime(2) on Linux; proc_pid_rusage and
// proc_pidinfo of libproc on macOS; QueryThreadCycleTime, GetThreadTimes and
// GetProcessMemoryInfo on Windows.

#include "BenchmarkSystem.hpp"

#if defined(_WIN32)
#    if !defined(NOMINMAX)
#        define NOMINMAX
#    endif
#    if !defined(WIN32_LEAN_AND_MEAN)
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
// psapi.h needs windows.h first. From version 2 on GetProcessMemoryInfo is in
// kernel32, so that no further library has to be linked.
#    if !defined(PSAPI_VERSION)
#        define PSAPI_VERSION 2
#    endif
#    include <psapi.h>
#else
#    include <time.h> // NOLINT(modernize-deprecated-headers): clock_gettime
#    include <unistd.h>
#    if defined(__linux__)
#        include <linux/perf_event.h>
#        include <sys/ioctl.h>
#        include <sys/resource.h>
#        include <sys/syscall.h>
#    elif defined(__APPLE__)
#        include <TargetConditionals.h>
#        if TARGET_OS_OSX
#            include <libproc.h>
#            include <sys/proc_info.h>
#            include <sys/resource.h>
#        endif
#    endif
#endif

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace Canonique::Catch3::Detail
{
    namespace
    {
        [[maybe_unused]] void
        SetTotal(CounterTotals &totals,
                 Counter counter,
                 std::uint64_t value,
                 CounterScope scope,
                 unsigned width = 64) noexcept
        {
            auto &total = totals[static_cast<std::size_t>(counter)];
            total.status = CounterStatus::kOk;
            total.value = value;
            total.scope = scope;
            total.width = width;
        }

        [[maybe_unused]] void
        SetFailure(CounterTotals &totals,
                   Counter counter,
                   CounterStatus status,
                   CounterScope scope,
                   int error) noexcept
        {
            auto &total = totals[static_cast<std::size_t>(counter)];
            total.status = status;
            total.scope = scope;
            total.systemError = error;
        }

#if defined(_WIN32)
        void
        SetLastFailure(CounterTotals &totals,
                       Counter counter,
                       CounterScope scope) noexcept
        {
            const DWORD error = GetLastError();
            SetFailure(totals,
                       counter,
                       error == ERROR_ACCESS_DENIED
                           ? CounterStatus::kPermissionDenied
                           : CounterStatus::kSystemError,
                       scope,
                       static_cast<int>(error));
        }

        /// A FILETIME counts intervals of 100 nanoseconds.
        [[nodiscard]] std::uint64_t
        Nanoseconds(const FILETIME &time) noexcept
        {
            ULARGE_INTEGER value{};
            value.LowPart = time.dwLowDateTime;
            value.HighPart = time.dwHighDateTime;
            return value.QuadPart * 100U;
        }

        class WindowsCounterSystem final: public CounterSystem
        {
        public:
            [[nodiscard]] CounterTotals
            ReadTotals() noexcept override
            {
                CounterTotals totals{};

                ULONG64 cycles = 0;
                if (QueryThreadCycleTime(GetCurrentThread(), &cycles) != 0)
                {
                    SetTotal(totals,
                             Counter::kCycles,
                             cycles,
                             CounterScope::kThread);
                }
                else
                {
                    SetLastFailure(totals,
                                   Counter::kCycles,
                                   CounterScope::kThread);
                }

                FILETIME creation{};
                FILETIME exit{};
                FILETIME kernel{};
                FILETIME user{};
                if (GetThreadTimes(GetCurrentThread(),
                                   &creation,
                                   &exit,
                                   &kernel,
                                   &user)
                    != 0)
                {
                    SetTotal(totals,
                             Counter::kCpuTime,
                             Nanoseconds(kernel) + Nanoseconds(user),
                             CounterScope::kThread);
                }
                else
                {
                    SetLastFailure(totals,
                                   Counter::kCpuTime,
                                   CounterScope::kThread);
                }

                PROCESS_MEMORY_COUNTERS memory{};
                memory.cb = sizeof(memory);
                if (GetProcessMemoryInfo(GetCurrentProcess(),
                                         &memory,
                                         sizeof(memory))
                    != 0)
                {
                    SetTotal(totals,
                             Counter::kPageFaults,
                             memory.PageFaultCount,
                             CounterScope::kProcess,
                             32);
                }
                else
                {
                    SetLastFailure(totals,
                                   Counter::kPageFaults,
                                   CounterScope::kProcess);
                }
                return totals;
            }
        };

        using PlatformCounterSystem = WindowsCounterSystem;
#else
#    if defined(CLOCK_THREAD_CPUTIME_ID)
        void
        ReadCpuTime(CounterTotals &totals) noexcept
        {
            timespec time{};
            if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) == 0)
            {
                SetTotal(totals,
                         Counter::kCpuTime,
                         static_cast<std::uint64_t>(time.tv_sec) * 1000000000U
                             + static_cast<std::uint64_t>(time.tv_nsec),
                         CounterScope::kThread);
            }
            else
            {
                SetFailure(totals,
                           Counter::kCpuTime,
                           CounterStatus::kSystemError,
                           CounterScope::kThread,
                           errno);
            }
        }
#    else
        void
        ReadCpuTime(CounterTotals & /*totals*/) noexcept
        {}
#    endif

#    if defined(__linux__)
        class LinuxCounterSystem final: public CounterSystem
        {
        public:
            [[nodiscard]] CounterTotals
            ReadTotals() noexcept override
            {
                CounterTotals totals{};
                // Page faults and context switches come from getrusage and not
                // from perf events: it needs no permission, and a user-space
                // perf event counts no context switch at all.
                rusage usage{};
                if (getrusage(RUSAGE_THREAD, &usage) == 0)
                {
                    SetTotal(totals,
                             Counter::kPageFaults,
                             static_cast<std::uint64_t>(usage.ru_minflt)
                                 + static_cast<std::uint64_t>(usage.ru_majflt),
                             CounterScope::kThread);
                    SetTotal(totals,
                             Counter::kContextSwitches,
                             static_cast<std::uint64_t>(usage.ru_nvcsw)
                                 + static_cast<std::uint64_t>(usage.ru_nivcsw),
                             CounterScope::kThread);
                }
                else
                {
                    const int error = errno;
                    for (const Counter counter :
                         { Counter::kPageFaults, Counter::kContextSwitches })
                    {
                        SetFailure(totals,
                                   counter,
                                   CounterStatus::kSystemError,
                                   CounterScope::kThread,
                                   error);
                    }
                }
                ReadCpuTime(totals);
                return totals;
            }

            [[nodiscard]] bool
            CountsAsEvent(Counter counter) const noexcept override
            {
                return Config(counter) >= 0;
            }

            [[nodiscard]] OpenedEvent
            OpenEvent(Counter counter, int leader) noexcept override
            {
                const int config = Config(counter);
                if (config < 0)
                {
                    return { -1, ENOSYS };
                }
                perf_event_attr attributes{};
                attributes.size = sizeof(attributes);
                attributes.type = PERF_TYPE_HARDWARE;
                attributes.config = static_cast<std::uint64_t>(config);
                // Only the leader is stopped; the others follow it.
                attributes.disabled = leader < 0 ? 1U : 0U;
                attributes.exclude_kernel = 1U;
                attributes.exclude_hv = 1U;
                attributes.read_format
                    = static_cast<std::uint64_t>(PERF_FORMAT_GROUP)
                      | static_cast<std::uint64_t>(
                          PERF_FORMAT_TOTAL_TIME_ENABLED)
                      | static_cast<std::uint64_t>(
                          PERF_FORMAT_TOTAL_TIME_RUNNING);
                // This thread, on whichever CPU it runs.
                const long descriptor = syscall(SYS_perf_event_open,
                                                &attributes,
                                                0,
                                                -1,
                                                leader,
                                                PERF_FLAG_FD_CLOEXEC);
                if (descriptor < 0)
                {
                    return { -1, errno };
                }
                return { static_cast<int>(descriptor), 0 };
            }

            [[nodiscard]] int
            EnableGroup(int leader) noexcept override
            {
                return ioctl(leader, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP)
                               == 0
                           ? 0
                           : errno;
            }

            [[nodiscard]] int
            DisableGroup(int leader) noexcept override
            {
                return ioctl(leader,
                             PERF_EVENT_IOC_DISABLE,
                             PERF_IOC_FLAG_GROUP)
                               == 0
                           ? 0
                           : errno;
            }

            [[nodiscard]] int
            ReadGroup(int leader,
                      std::uint64_t *words,
                      std::size_t count) noexcept override
            {
                const std::size_t size = count * sizeof(std::uint64_t);
                const ssize_t got = read(leader, words, size);
                if (got < 0)
                {
                    return errno;
                }
                return static_cast<std::size_t>(got) == size ? 0 : EIO;
            }

            void
            CloseEvent(int descriptor) noexcept override
            {
                static_cast<void>(close(descriptor));
            }

        private:
            /// The hardware event of a counter, or -1.
            [[nodiscard]] static int
            Config(Counter counter) noexcept
            {
                switch (counter)
                {
                    case Counter::kCycles:
                        return PERF_COUNT_HW_CPU_CYCLES;
                    case Counter::kInstructions:
                        return PERF_COUNT_HW_INSTRUCTIONS;
                    case Counter::kBranches:
                        return PERF_COUNT_HW_BRANCH_INSTRUCTIONS;
                    case Counter::kBranchMisses:
                        return PERF_COUNT_HW_BRANCH_MISSES;
                    case Counter::kCacheMisses:
                        return PERF_COUNT_HW_CACHE_MISSES;
                    case Counter::kCpuTime:
                    case Counter::kPageFaults:
                    case Counter::kContextSwitches:
                        break;
                }
                return -1;
            }
        };

        using PlatformCounterSystem = LinuxCounterSystem;
#    elif defined(__APPLE__) && TARGET_OS_OSX
        /// macOS counts instructions and cycles for the process only, and a
        /// machine without these counters, as most virtual ones, reports 0.
        void
        SetHardwareTotal(CounterTotals &totals,
                         Counter counter,
                         std::uint64_t value) noexcept
        {
            if (value == 0)
            {
                SetFailure(totals,
                           counter,
                           CounterStatus::kNoHardwareCounter,
                           CounterScope::kProcess,
                           0);
                return;
            }
            SetTotal(totals, counter, value, CounterScope::kProcess);
        }

        class MacCounterSystem final: public CounterSystem
        {
        public:
            [[nodiscard]] CounterTotals
            ReadTotals() noexcept override
            {
                CounterTotals totals{};
                rusage_info_v4 usage{};
                // The declared parameter type is a pointer to the buffer type
                // of no particular version.
                if (proc_pid_rusage(getpid(),
                                    RUSAGE_INFO_V4,
                                    reinterpret_cast<rusage_info_t *>(&usage))
                    == 0)
                {
                    SetHardwareTotal(totals, Counter::kCycles, usage.ri_cycles);
                    SetHardwareTotal(totals,
                                     Counter::kInstructions,
                                     usage.ri_instructions);
                }
                else
                {
                    const int error = errno;
                    for (const Counter counter :
                         { Counter::kCycles, Counter::kInstructions })
                    {
                        SetFailure(totals,
                                   counter,
                                   CounterStatus::kSystemError,
                                   CounterScope::kProcess,
                                   error);
                    }
                }

                // The resource usage of version 4 has no page faults and no
                // context switches; the task information has both.
                proc_taskinfo task{};
                if (proc_pidinfo(getpid(),
                                 PROC_PIDTASKINFO,
                                 0,
                                 &task,
                                 sizeof(task))
                    == static_cast<int>(sizeof(task)))
                {
                    SetTotal(totals,
                             Counter::kPageFaults,
                             static_cast<std::uint32_t>(task.pti_faults),
                             CounterScope::kProcess,
                             32);
                    SetTotal(totals,
                             Counter::kContextSwitches,
                             static_cast<std::uint32_t>(task.pti_csw),
                             CounterScope::kProcess,
                             32);
                }
                else
                {
                    const int error = errno;
                    for (const Counter counter :
                         { Counter::kPageFaults, Counter::kContextSwitches })
                    {
                        SetFailure(totals,
                                   counter,
                                   CounterStatus::kSystemError,
                                   CounterScope::kProcess,
                                   error);
                    }
                }
                ReadCpuTime(totals);
                return totals;
            }
        };

        using PlatformCounterSystem = MacCounterSystem;
#    else
        class PortableCounterSystem final: public CounterSystem
        {
        public:
            [[nodiscard]] CounterTotals
            ReadTotals() noexcept override
            {
                CounterTotals totals{};
                ReadCpuTime(totals);
                return totals;
            }
        };

        using PlatformCounterSystem = PortableCounterSystem;
#    endif
#endif
    } // namespace

    std::unique_ptr<CounterSystem>
    MakeCounterSystem()
    {
        return std::make_unique<PlatformCounterSystem>();
    }
} // namespace Canonique::Catch3::Detail
