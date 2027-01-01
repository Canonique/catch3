// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// A test binary whose tests misbehave on purpose. The runner's integration
// tests start it and check what the runner made of each misbehaviour.

#include <Canonique/BenchmarkEngine.hpp>
#include <Canonique/Catch3/Benchmark.hpp>
#include <Canonique/Catch3/Fixture.hpp>
#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/Mock.hpp>
#include <Progmasoft/Catch3/Runner.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

namespace
{
    /// The value of the environment variable `name`, if it is set.
    std::optional<std::string>
    Environment(const char *name)
    {
#if defined(_WIN32)
        char *value = nullptr;
        std::size_t length = 0;
        if (_dupenv_s(&value, &length, name) != 0 || value == nullptr)
        {
            return std::nullopt;
        }
        std::string result{ value };
        std::free(value);
        return result;
#else
        const char *value = std::getenv(name);
        return value == nullptr ? std::nullopt
                                : std::optional<std::string>{ value };
#endif
    }

    /// A directory the integration test gives every run of the fixture, to
    /// count attempts across worker processes.
    std::filesystem::path
    StateDirectory()
    {
        const auto directory = Environment("CATCH3_FIXTURE_STATE");
        return directory ? std::filesystem::path{ *directory }
                         : std::filesystem::path{};
    }

    /// How often `name` ran before, counted in a file; increments it.
    int
    CountRun(const std::string &name)
    {
        const auto file = StateDirectory() / (name + ".count");
        int count = 0;
        {
            std::ifstream input(file);
            input >> count;
        }
        std::ofstream output(file, std::ios::trunc);
        output << count + 1;
        return count;
    }

    /// Time that passes only as a gate fixture says, so that its results
    /// depend on no speed.
    class FixtureClock final: public Canonique::Catch3::BenchmarkClock
    {
    public:
        std::int64_t
        Now() noexcept override
        {
            return time_;
        }

        void
        Advance(std::int64_t nanoseconds) noexcept
        {
            time_ += nanoseconds;
        }

    private:
        std::int64_t time_ = 1000;
    };

    /// The machine of the gate fixtures: its own clock, without costs to take
    /// off, and otherwise what a run of the program has.
    class FixtureMachine final: public Canonique::Catch3::Detail::BenchSystem
    {
    public:
        FixtureClock clock;

        Canonique::Catch3::BenchmarkClock &
        Clock() noexcept override
        {
            return clock;
        }

        std::optional<Canonique::Catch3::ClockCalibration>
        Calibration() override
        {
            return Canonique::Catch3::ClockCalibration{};
        }

        const Canonique::Catch3::BenchSettings &
        Settings() const noexcept override
        {
            return real_.Settings();
        }

        void
        Publish(const Canonique::Catch3::BenchReport &report) override
        {
            real_.Publish(report);
        }

    private:
        Canonique::Catch3::Detail::SteadyBenchSystem real_;
    };

    /// A benchmark whose iteration takes what CATCH3_FIXTURE_BENCH_NS says,
    /// 100 ns by default. One process in turn is a nanosecond or two slower,
    /// as processes differ.
    void
    MeasureOnFixtureMachine(const std::string &name)
    {
        const auto text = Environment("CATCH3_FIXTURE_BENCH_NS");
        const std::int64_t cost
            = (text ? std::stoll(*text) : 100) + CountRun(name) % 3;
        FixtureMachine machine;
        std::int64_t calls = 0;
        Canonique::Catch3::Bench(name, machine)
            .epochs(12)
            .iterations(4)
            .run([&] {
                machine.clock.Advance(cost + (calls++ / 4) % 3);
            });
    }

    bool polluted = false;
} // namespace

TEST_CASE("fixture passes", "[fixture][pass]")
{
    REQUIRE(1 + 1 == 2);
}

TEST_CASE("fixture prints", "[fixture][pass]")
{
    std::cout << "said through std::cout\n";
    std::cerr << "said through std::cerr\n";
    CHECK(true);
}

TEST_CASE("fixture fails", "[fixture][fail]")
{
    const int expected = 3;
    SECTION("in a section")
    {
        CHECK(1 + 1 == expected);
    }
}

TEST_CASE("fixture throws", "[fixture][fail]")
{
    throw std::runtime_error("broken on purpose");
}

TEST_CASE("fixture crashes", "[fixture][crash]")
{
    SECTION("deep down")
    {
        CHECK(true);
        std::abort();
    }
}

TEST_CASE("fixture hangs", "[fixture][hang][!timeout:1]")
{
    CHECK(true);
    std::this_thread::sleep_for(std::chrono::seconds(60));
}

TEST_CASE("fixture is flaky", "[fixture][flaky]")
{
    // Fails the first time it runs, passes afterwards.
    REQUIRE(CountRun("flaky") > 0);
}

TEST_CASE("fixture alternates", "[fixture][alternate]")
{
    // Fails on every even run: flaky on every run of the runner.
    REQUIRE(CountRun("alternates") % 2 == 1);
}

TEST_CASE("fixture innocent one", "[fixture][order]")
{
    CHECK(true);
}

TEST_CASE("fixture polluter", "[fixture][order]")
{
    polluted = true;
    CHECK(true);
}

TEST_CASE("fixture innocent two", "[fixture][order]")
{
    CHECK(true);
}

TEST_CASE("fixture victim", "[fixture][order]")
{
    REQUIRE_FALSE(polluted);
}

TEST_CASE("fixture base", "[fixture][deps]")
{
    FAIL("the base is broken");
}

TEST_CASE("fixture dependent", "[fixture][deps][!depends:fixture base]")
{
    CHECK(true);
}

TEST_CASE("fixture temporary directory", "[fixture][temp]")
{
    const auto directory = Progmasoft::Catch3::TestTemporaryDirectory();
    REQUIRE(std::filesystem::exists(directory));
    REQUIRE(std::filesystem::equivalent(std::filesystem::temp_directory_path(),
                                        directory));
    std::ofstream(directory / "scratch.txt") << "kept only on failure";
    CHECK_FALSE(Environment("CATCH3_FIXTURE_FAIL_TEMP").has_value());
}

TEST_CASE("fixture slow one", "[fixture][slow]")
{
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(true);
}

TEST_CASE("fixture slow two", "[fixture][slow]")
{
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(true);
}

TEST_CASE("fixture slow three", "[fixture][slow]")
{
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(true);
}

TEST_CASE("fixture slow four", "[fixture][slow]")
{
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(true);
}

TEST_CASE("fixture mock unexpected call", "[fixture][mock]")
{
    Progmasoft::Catch3::MockFunction<int(std::string)> get{ "Get" };
    CATCH3_EXPECT_CALL(get)("a").Returns(1);
    CHECK(get("a") == 1);
    CHECK(get("b") == 0);
}

TEST_CASE("fixture mock with no expectations", "[fixture][mock]")
{
    CATCH3_MOCK_FUNCTION(tick, void());
    tick();
}

TEST_CASE("fixture mock unmet expectation", "[fixture][mock]")
{
    CATCH3_MOCK_FUNCTION(tick, void());
    CATCH3_EXPECT_CALL(tick)().Times(2);
    tick();
}

TEST_CASE("fixture mock too many calls", "[fixture][mock]")
{
    CATCH3_MOCK_FUNCTION(tick, void());
    CATCH3_EXPECT_CALL(tick)();
    tick();
    tick();
}

TEST_CASE("fixture mock out of order", "[fixture][mock]")
{
    Progmasoft::Catch3::Sequence order;
    CATCH3_MOCK_FUNCTION(first, void());
    CATCH3_MOCK_FUNCTION(second, void());
    CATCH3_EXPECT_CALL(first)().InSequence(order);
    CATCH3_EXPECT_CALL(second)().InSequence(order);
    second();
}

TEST_CASE("fixture mock past its step", "[fixture][mock]")
{
    Progmasoft::Catch3::Sequence order;
    CATCH3_MOCK_FUNCTION(first, void());
    CATCH3_MOCK_FUNCTION(second, void());
    CATCH3_EXPECT_CALL(first)().AtLeast(1).InSequence(order);
    CATCH3_EXPECT_CALL(second)().InSequence(order);
    first();
    second();
    first();
}

TEST_CASE("fixture mock with nothing to return", "[fixture][mock]")
{
    CATCH3_MOCK_FUNCTION(name, std::string & ());
    CATCH3_EXPECT_CALL(name)();
    name();
    FAIL("the call above leaves the test case");
}

TEST_CASE("fixture mock left by a failure", "[fixture][mock]")
{
    CATCH3_MOCK_FUNCTION(tick, void());
    CATCH3_EXPECT_CALL(tick)();
    FAIL("the test's own failure");
}

namespace
{
    /// A mock class for the strictness fixtures; not final, so that
    /// NiceMock and its siblings can wrap it.
    class FixtureCounter
    {
    public:
        CATCH3_MOCK_METHOD(int, Next, (int));
    };
} // namespace

TEST_CASE("fixture mock strict uninteresting call", "[fixture][mock]")
{
    Progmasoft::Catch3::StrictMock<FixtureCounter> counter;
    CHECK(counter.Next(1) == 0);
}

TEST_CASE("fixture mock nice unexpected arguments", "[fixture][mock]")
{
    // Nice allows calls of a function nothing was expected of, not calls an
    // expectation of that function refuses.
    Progmasoft::Catch3::NiceMock<FixtureCounter> counter;
    CATCH3_EXPECT_CALL(counter.NextMock)(1).Returns(2);
    CHECK(counter.Next(1) == 2);
    CHECK(counter.Next(5) == 0);
}

TEST_CASE("fixture mock fewer calls than WillOnce", "[fixture][mock]")
{
    FixtureCounter counter;
    CATCH3_EXPECT_CALL(counter.NextMock)(Progmasoft::Catch3::Any)
        .WillOnce(Progmasoft::Catch3::Actions::Return(1))
        .WillOnce(Progmasoft::Catch3::Actions::Return(2));
    CHECK(counter.Next(0) == 1);
}

TEST_CASE("fixture mock call after retirement", "[fixture][mock]")
{
    FixtureCounter counter;
    CATCH3_EXPECT_CALL(counter.NextMock)(Progmasoft::Catch3::Any)
        .WillOnce(Progmasoft::Catch3::Actions::Return(1))
        .RetiresOnSaturation();
    CHECK(counter.Next(0) == 1);
    CHECK(counter.Next(9) == 0);
}

TEST_CASE("fixture mock combined matcher unexpected call", "[fixture][mock]")
{
    Progmasoft::Catch3::MockFunction<int(std::string)> get{ "Get" };
    CATCH3_EXPECT_CALL(get)(
        Canonique::Catch3::AllOf(
            Catch::Matchers::StartsWith("a"),
            Canonique::Catch3::Not(Canonique::Catch3::AnyOf("ab", "ac"))))
        .Returns(1);
    CHECK(get("az") == 1);
    CHECK(get("ab") == 0);
}

TEST_CASE("fixture mock naggy uninteresting call", "[fixture][mock-naggy]")
{
    Progmasoft::Catch3::NaggyMock<FixtureCounter> counter;
    CATCH3_ON_CALL(counter.NextMock)(Progmasoft::Catch3::Any).Returns(7);
    CHECK(counter.Next(3) == 7);
}

TEST_CASE("fixture mock outlives the run", "[fixture][mock-exit]")
{
    static auto *mock = new Progmasoft::Catch3::MockFunction<void()>{ "late" };
    CATCH3_EXPECT_CALL (*mock)();
    std::atexit([] {
        delete mock;
    });
}

TEST_CASE("fixture skips", "[fixture][skip]")
{
    SKIP("not on this machine");
}

// Fixture lifecycles that go wrong. Hidden: tests/Canonique/Fixture.tests.cpp
// selects them.
namespace
{
    struct ReportsVerdict: Canonique::Catch3::LifecycleFixture
    {
        void
        TearDown() override
        {
            std::cout << "verdict: " << TestFailed() << "\n";
        }
    };

    struct NoisyDestructor
    {
        // NOLINTNEXTLINE(bugprone-unsafe-to-allow-exceptions)
        ~NoisyDestructor() noexcept(false)
        {
            throw std::runtime_error("destructor boom");
        }
    };

    struct OwnsNoisy: Canonique::Catch3::LifecycleFixture
    {
        void
        SetUp() override
        {
            static_cast<void>(Own<NoisyDestructor>());
        }
    };

    struct AfterEachThrows: Canonique::Catch3::LifecycleFixture
    {
        void
        AfterEachRun() override
        {
            throw std::runtime_error("after-each boom");
        }
    };

    struct PersistentAfterEachThrows: Canonique::Catch3::LifecycleFixture
    {
        void
        AfterEachRun() override
        {
            throw std::runtime_error("persistent after-each boom");
        }
    };

    struct AssertsInSetUp: Canonique::Catch3::LifecycleFixture
    {
        void
        SetUp() override
        {
            FAIL_CHECK("persistent set-up boom");
        }
    };

    struct ThrowsInTearDown: Canonique::Catch3::LifecycleFixture
    {
        void
        TearDown() override
        {
            throw std::runtime_error("tear-down boom");
        }
    };
} // namespace

CATCH3_FIXTURE_TEST_CASE(ReportsVerdict,
                         "lifecycle failed check",
                         "[.][lifecycle]")
{
    FAIL_CHECK("fixture body boom");
}

CATCH3_FIXTURE_TEST_CASE(OwnsNoisy,
                         "lifecycle destructor throws",
                         "[.][lifecycle]")
{
    SUCCEED();
}

CATCH3_FIXTURE_TEST_CASE(AfterEachThrows,
                         "lifecycle after each throws",
                         "[.][lifecycle]")
{
    SECTION("only")
    {
        SUCCEED();
    }
}

CATCH3_PERSISTENT_FIXTURE_TEST_CASE(PersistentAfterEachThrows,
                                    "lifecycle persistent after each throws",
                                    "[.][lifecycle]")
{
    SUCCEED();
}

CATCH3_PERSISTENT_FIXTURE_TEST_CASE(AssertsInSetUp,
                                    "lifecycle set up asserts",
                                    "[.][lifecycle]")
{
    SUCCEED();
}

CATCH3_PERSISTENT_FIXTURE_TEST_CASE(ThrowsInTearDown,
                                    "lifecycle tear down throws",
                                    "[.][lifecycle]")
{
    SUCCEED();
}

// Benchmarks with a fixed amount of work, so that the tests of their reports
// depend on no speed. BENCHMARK_CASE hides them from every other run.
BENCHMARK_CASE("fixture benchmark", "[benchfixture]")
{
    Canonique::Catch3::BenchGroup("names, \"quoted\" | piped")
        .epochs(3)
        .iterations(5)
        .baseline("base",
                  [] {
                      return 1;
                  })
        .candidate("other\nline",
                   [] {
                       return 2;
                   })
        .run();
}

BENCHMARK_CASE("fixture benchmark budget", "[benchfixture]")
{
    // The fixture has no allocation hooks, so the budget cannot be known,
    // and an unknown budget is not kept.
    Canonique::Catch3::Bench("budget")
        // Settings of its own, for what catch3.json and the command line
        // make of them.
        .threshold(0.2)
        .counters(true)
        .epochs(2)
        .iterations(1)
        .expectZeroAllocations()
        .run([] {
        });
}

// For the tests of baselines, of the gate and of --bench-processes. They
// measure only when those tests say how long their work takes, so that a run
// of every benchmark of this binary has the results it had without them.
BENCHMARK_CASE("fixture gate", "[gatefixture]")
{
    if (!Environment("CATCH3_FIXTURE_BENCH_NS"))
    {
        return;
    }
    MeasureOnFixtureMachine("gate");
    if (Environment("CATCH3_FIXTURE_BENCH_EXTRA"))
    {
        MeasureOnFixtureMachine("extra");
    }
}

BENCHMARK_CASE("fixture gate failing", "[gatefail]")
{
    if (!Environment("CATCH3_FIXTURE_BENCH_NS"))
    {
        return;
    }
    const int run = CountRun("gate-failing-processes");
    MeasureOnFixtureMachine("failing");
    if (run == 1)
    {
        FAIL("the second process of this benchmark fails");
    }
}

// A benchmark in a test that does not say it is one.
TEST_CASE("fixture gate untagged", "[.][gateuntagged]")
{
    if (Environment("CATCH3_FIXTURE_BENCH_NS"))
    {
        MeasureOnFixtureMachine("untagged");
    }
    SUCCEED();
}
