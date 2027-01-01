// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/BenchmarkSystem.hpp>
#include <Canonique/Catch3/Benchmark/Affinity.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

using Canonique::Catch3::CpuPin;
using Canonique::Catch3::Detail::AffinityResult;
using Canonique::Catch3::Detail::AffinitySystem;
using Canonique::Catch3::Detail::SystemAffinity;
using Canonique::Catch3::PinStatus;
using Canonique::Catch3::PinStatusName;

namespace
{
    class FakeAffinity final: public AffinitySystem
    {
    public:
        AffinityResult
        ReadCpus(std::vector<int> &cpus) override
        {
            if (readResult.status == PinStatus::kOk)
            {
                cpus = current;
            }
            return readResult;
        }

        AffinityResult
        WriteCpus(const std::vector<int> &cpus) override
        {
            writes.push_back(cpus);
            if (writeResult.status == PinStatus::kOk)
            {
                current = cpus;
            }
            return writeResult;
        }

        std::vector<int> current{ 0, 1, 2, 3 };
        std::vector<std::vector<int>> writes;
        AffinityResult readResult;
        AffinityResult writeResult;
    };
} // namespace

TEST_CASE("A pin holds one CPU and gives the others back",
          "[canonique][benchmark][affinity]")
{
    FakeAffinity system;
    {
        const CpuPin pin(2, system);
        CHECK(pin.Status() == PinStatus::kOk);
        CHECK(pin.SystemError() == 0);
        CHECK(system.current == std::vector<int>{ 2 });
        {
            const CpuPin inner(1, system);
            CHECK(inner.Status() == PinStatus::kOk);
            CHECK(system.current == std::vector<int>{ 1 });
        }
        CHECK(system.current == std::vector<int>{ 2 });
    }
    CHECK(system.current == std::vector<int>{ 0, 1, 2, 3 });
    CHECK(system.writes.size() == 4);
}

TEST_CASE("A refused pin changes nothing", "[canonique][benchmark][affinity]")
{
    FakeAffinity system;

    SECTION("the CPUs cannot be read, so the pin could not be undone")
    {
        system.readResult = { PinStatus::kPermissionDenied, 13 };
        {
            const CpuPin pin(1, system);
            CHECK(pin.Status() == PinStatus::kPermissionDenied);
            CHECK(pin.SystemError() == 13);
        }
        CHECK(system.writes.empty());
    }
    SECTION("the system refuses the CPU")
    {
        system.writeResult = { PinStatus::kInvalidCpu, 22 };
        {
            const CpuPin pin(9, system);
            CHECK(pin.Status() == PinStatus::kInvalidCpu);
            CHECK(pin.SystemError() == 22);
        }
        // Nothing was changed, so nothing is restored.
        CHECK(system.writes.size() == 1);
    }
    SECTION("no CPU has a negative number")
    {
        {
            const CpuPin pin(-1, system);
            CHECK(pin.Status() == PinStatus::kInvalidCpu);
        }
        CHECK(system.writes.empty());
    }
    SECTION("the system cannot pin at all")
    {
        system.readResult = { PinStatus::kUnsupported, 0 };
        const CpuPin pin(0, system);
        CHECK(pin.Status() == PinStatus::kUnsupported);
        CHECK(system.writes.empty());
    }
}

TEST_CASE("A pin ended on another thread leaves that thread alone",
          "[canonique][benchmark][affinity]")
{
    FakeAffinity system;
    auto pin = std::make_unique<CpuPin>(3, system);

    std::thread([&] {
        pin.reset();
    }).join();

    CHECK(system.writes.size() == 1);
}

TEST_CASE("Pin statuses have names", "[canonique][benchmark][affinity]")
{
    CHECK(PinStatusName(PinStatus::kOk) == "ok");
    CHECK(PinStatusName(PinStatus::kInvalidCpu) == "no such CPU");
    CHECK(PinStatusName(PinStatus::kUnsupported)
          == "not supported on this system");
}

// What follows pins the thread of the test on this machine, which a sandbox
// may refuse. Either way the CPUs it may run on are the same afterwards.
TEST_CASE("Pinning on this system is undone at the end of the scope",
          "[canonique][benchmark][affinity]")
{
    std::vector<int> before;
    const auto read = SystemAffinity().ReadCpus(before);

#if defined(__linux__) || defined(_WIN32)
    REQUIRE(read.status == PinStatus::kOk);
    REQUIRE_FALSE(before.empty());
    {
        const CpuPin pin(before.back());
        INFO(PinStatusName(pin.Status()) << ", error " << pin.SystemError());
        std::vector<int> during;
        REQUIRE(SystemAffinity().ReadCpus(during).status == PinStatus::kOk);
        if (pin.Status() == PinStatus::kOk)
        {
            CHECK(during == std::vector<int>{ before.back() });
        }
        else
        {
            CHECK(during == before);
        }
    }
    {
        const CpuPin missing(100000);
        CHECK(missing.Status() != PinStatus::kOk);
    }
    std::vector<int> after;
    REQUIRE(SystemAffinity().ReadCpus(after).status == PinStatus::kOk);
    CHECK(after == before);
#else
    CHECK(read.status == PinStatus::kUnsupported);
    const CpuPin pin(0);
    CHECK(pin.Status() == PinStatus::kUnsupported);
#endif
}
