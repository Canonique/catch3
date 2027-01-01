// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// This program does not replace operator new. What the hooks count is tested
// in Allocations/BenchmarkAllocationHooks.tests.cpp, which is a program of its
// own so that the hooks stay out of every other test.

#include <Canonique/Catch3/Benchmark/Allocations.hpp>
#include <Canonique/Catch3/Benchmark/Optimizer.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <vector>

using Canonique::Catch3::AllocationHooksInstalled;
using Canonique::Catch3::AllocationScope;
using Canonique::Catch3::DoNotOptimize;

TEST_CASE("Without the hooks allocations are unknown, not none",
          "[canonique][benchmark][allocations]")
{
    CHECK_FALSE(AllocationHooksInstalled());

    const AllocationScope scope;
    std::vector<int> values(100, 1);
    DoNotOptimize(values.data());

    CHECK_FALSE(scope.Counts().has_value());
}
