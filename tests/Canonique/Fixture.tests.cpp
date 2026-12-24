// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Fixture.hpp>
#include <Canonique/Catch3/IsolatedFilesystem.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>

#include "../Progmasoft/RunnerFixtureClient.hpp"

#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using Canonique::Catch3::IsolatedFilesystem;
using Canonique::Catch3::LifecycleFixture;
using Canonique::Catch3::ResourceScope;

namespace
{
    struct TrackedResource final
    {
        TrackedResource(std::vector<std::string> &target, std::string label)
            : log(&target)
            , name(std::move(label))
        {
            log->push_back("acquire:" + name);
        }

        TrackedResource(const TrackedResource &) = delete;
        TrackedResource &
        operator=(const TrackedResource &) = delete;

        ~TrackedResource()
        {
            log->push_back("release:" + name);
        }

        std::vector<std::string> *log;
        std::string name;
    };

    class OrderedFixture: public LifecycleFixture
    {
    public:
        void
        SetUp() override
        {
            events.emplace_back("setup");
            first = &Own<TrackedResource>(events, "first");
            OnTeardown([this] {
                events.emplace_back("hook");
            });
            second = &Own<TrackedResource>(events, "second");
        }

        void
        TearDown() override
        {
            events.emplace_back(TestFailed() ? "teardown:failed"
                                             : "teardown:ok");
        }

        std::vector<std::string> events;
        TrackedResource *first = nullptr;
        TrackedResource *second = nullptr;
    };

    class FailingSetUpFixture: public LifecycleFixture
    {
    public:
        void
        SetUp() override
        {
            events.emplace_back("setup:start");
            Own<TrackedResource>(events, "partial");
            OnTeardown([this] {
                events.emplace_back("partial-hook");
            });
            throw std::runtime_error("setup boom");
        }

        void
        TearDown() override
        {
            events.emplace_back("teardown-must-not-run");
        }

        std::vector<std::string> events;
    };

    class ThrowingTearDownFixture: public LifecycleFixture
    {
    public:
        void
        SetUp() override
        {
            OnTeardown([this] {
                events.emplace_back("first-registered");
            });
            OnTeardown([] {
                throw std::runtime_error("cleanup boom");
            });
            OnTeardown([this] {
                events.emplace_back("last-registered");
            });
        }

        void
        TearDown() override
        {
            events.emplace_back("teardown");
            throw std::runtime_error("teardown boom");
        }

        std::vector<std::string> events;
    };

    class PerSectionFixture: public LifecycleFixture
    {
    public:
        void
        SetUp() override
        {
            workspace = &Own<IsolatedFilesystem>("fixture-");
            workspace->WriteFile("seed.txt", "initial");
            ++setupCount;
        }

        void
        TearDown() override
        {
            ++teardownCount;
        }

        IsolatedFilesystem *workspace = nullptr;
        int setupCount = 0;
        int teardownCount = 0;
    };

    class SharedPersistentFixture: public LifecycleFixture
    {
    public:
        void
        SetUp() override
        {
            ++setupRuns;
            sharedLog.emplace_back("setup");
            workspace = &Own<IsolatedFilesystem>("persistent-");
            workspace->WriteFile("shared.txt", "ready");
        }

        void
        BeforeEachRun() override
        {
            sharedLog.emplace_back("before:" + std::to_string(RunCount()));
        }

        void
        AfterEachRun() override
        {
            sharedLog.emplace_back("after:" + std::to_string(RunCount()));
        }

        void
        TearDown() override
        {
            sharedLog.emplace_back("teardown");
        }

        int setupRuns = 0;
        IsolatedFilesystem *workspace = nullptr;
        std::vector<std::string> sharedLog;
    };
} // namespace

TEST_CASE("ResourceScope releases owned objects and hooks in strict LIFO order",
          "[progmasoft][fixture]")
{
    std::vector<std::string> log;
    {
        ResourceScope scope;
        [[maybe_unused]] auto &a = scope.Own<TrackedResource>(log, "a");
        CHECK(a.name == "a");
        scope.OnTeardown([&log] {
            log.emplace_back("callback");
        });
        [[maybe_unused]] auto &handle = scope.OwnWithDeleter(
            42,
            [&log](int value) {
                log.push_back("custom:" + std::to_string(value));
            });
        CHECK(handle == 42);
        CHECK(scope.Size() == 3);
        CHECK_FALSE(scope.Empty());
    }
    CHECK(log
          == std::vector<std::string>{
              "acquire:a", "custom:42", "callback", "release:a" });
}

TEST_CASE("ResourceScope rejects empty callbacks and keeps draining after errors",
          "[progmasoft][fixture]")
{
    ResourceScope scope;
    CHECK_THROWS_AS(scope.OnTeardown(std::function<void()>{}),
                    std::invalid_argument);

    std::vector<std::string> ran;
    scope.OnTeardown([&ran] {
        ran.emplace_back("first");
    });
    scope.OnTeardown([] {
        throw std::runtime_error("middle failed");
    });
    scope.OnTeardown([&ran] {
        ran.emplace_back("last");
    });

    const auto errors = scope.Drain();
    CHECK(scope.Empty());
    CHECK(ran == std::vector<std::string>{ "last", "first" });
    REQUIRE(errors.size() == 1);
    CHECK(errors.front() == "middle failed");
}

TEST_CASE("LifecycleFixture runs SetUp, body, TearDown and LIFO cleanup",
          "[progmasoft][fixture]")
{
    OrderedFixture fixture;
    LifecycleFixture::RunLifecycle(fixture, [&fixture] {
        CHECK(fixture.SetUpCompleted());
        CHECK(fixture.RunCount() == 1);
        CHECK(fixture.TeardownCount() == 3);
        CHECK(fixture.first->name == "first");
        CHECK(fixture.second->name == "second");
        fixture.events.emplace_back("body");
    });
    CHECK_FALSE(fixture.TestFailed());
    CHECK(fixture.TeardownErrors().empty());
    CHECK(fixture.events
          == std::vector<std::string>{
              "setup",
              "acquire:first",
              "acquire:second",
              "body",
              "teardown:ok",
              "release:second",
              "hook",
              "release:first" });
}

TEST_CASE("LifecycleFixture cleans up on body failure and reports TestFailed",
          "[progmasoft][fixture]")
{
    OrderedFixture fixture;
    CHECK_THROWS_AS(
        LifecycleFixture::RunLifecycle(fixture,
                                       [&fixture] {
                                           fixture.events.emplace_back("boom");
                                           throw std::runtime_error("body");
                                       }),
        std::runtime_error);
    CHECK(fixture.TestFailed());
    CHECK(fixture.events
          == std::vector<std::string>{
              "setup",
              "acquire:first",
              "acquire:second",
              "boom",
              "teardown:failed",
              "release:second",
              "hook",
              "release:first" });
}

TEST_CASE("LifecycleFixture releases partial resources when SetUp throws",
          "[progmasoft][fixture]")
{
    FailingSetUpFixture fixture;
    CHECK_THROWS_AS(
        LifecycleFixture::RunLifecycle(fixture,
                                       [] {
                                           FAIL("body must not run");
                                       }),
        std::runtime_error);
    CHECK_FALSE(fixture.SetUpCompleted());
    CHECK(fixture.TestFailed());
    CHECK(fixture.RunCount() == 0);
    CHECK(fixture.events
          == std::vector<std::string>{
              "setup:start",
              "acquire:partial",
              "partial-hook",
              "release:partial" });
}

TEST_CASE("LifecycleFixture tears down on SKIP without marking TestFailed",
          "[progmasoft][fixture]")
{
    OrderedFixture fixture;
    CHECK_THROWS_AS(
        LifecycleFixture::RunLifecycle(fixture,
                                       [&fixture] {
                                           fixture.events.emplace_back("skip");
                                           throw Catch::TestSkipException();
                                       }),
        Catch::TestSkipException);
    CHECK_FALSE(fixture.TestFailed());
    CHECK(fixture.events
          == std::vector<std::string>{
              "setup",
              "acquire:first",
              "acquire:second",
              "skip",
              "teardown:ok",
              "release:second",
              "hook",
              "release:first" });
}

TEST_CASE("LifecycleFixture drains all resources even when TearDown throws",
          "[progmasoft][fixture]")
{
    ThrowingTearDownFixture fixture;
    fixture.SetUp();
    CHECK(fixture.TeardownCount() == 3);
    std::vector<std::string> errors;
    try
    {
        fixture.TearDown();
    }
    catch (const std::exception &ex)
    {
        errors.emplace_back(ex.what());
    }
    const auto drainErrors = fixture.DrainResources();
    CHECK(fixture.TeardownCount() == 0);
    CHECK(fixture.events
          == std::vector<std::string>{
              "teardown", "last-registered", "first-registered" });
    REQUIRE(errors.size() == 1);
    CHECK(errors.front() == "teardown boom");
    REQUIRE(drainErrors.size() == 1);
    CHECK(drainErrors.front() == "cleanup boom");
}

CATCH3_FIXTURE_TEST_CASE(PerSectionFixture,
                         "CATCH3_FIXTURE_TEST_CASE isolates each section",
                         "[progmasoft][fixture]")
{
    REQUIRE(SetUpCompleted());
    CHECK(setupCount == 1);
    CHECK(teardownCount == 0);
    CHECK(RunCount() == 1);
    CHECK(workspace->ReadFile("seed.txt") == "initial");

    SECTION("first section writes a file")
    {
        workspace->WriteFile("only-first.txt", "1");
        CHECK(workspace->Exists("only-first.txt"));
    }

    SECTION("second section starts from a fresh fixture and filesystem")
    {
        CHECK_FALSE(workspace->Exists("only-first.txt"));
        CHECK(workspace->ReadFile("seed.txt") == "initial");
    }
}

CATCH3_PERSISTENT_FIXTURE_TEST_CASE(
    SharedPersistentFixture,
    "CATCH3_PERSISTENT_FIXTURE_TEST_CASE shares setup and wraps each section",
    "[progmasoft][fixture]")
{
    REQUIRE(SetUpCompleted());
    CHECK(setupRuns == 1);

    SECTION("first section mutates shared workspace")
    {
        CHECK(RunCount() == 1);
        CHECK(workspace->ReadFile("shared.txt") == "ready");
        workspace->WriteFile("shared.txt", "updated");
        CHECK(sharedLog
              == std::vector<std::string>{ "setup", "before:1" });
    }

    SECTION("second section sees shared state and prior AfterEachRun")
    {
        CHECK(RunCount() == 2);
        CHECK(workspace->ReadFile("shared.txt") == "updated");
        CHECK(sharedLog
              == std::vector<std::string>{
                  "setup", "before:1", "after:1", "before:2" });
    }
}

// The lifecycles of RunnerFixture.cpp that go wrong: each has to fail its
// test, report what went wrong once and leave the process alive.
TEST_CASE("fixture lifecycle failures reach the verdict",
          "[progmasoft][fixture]")
{
    const FixtureClient::Scratch scratch;
    const auto run = FixtureClient::RunFixture(
        scratch, { "--no-history", "--retries=off", "[lifecycle]" });
    INFO(run.output);
    CHECK(FixtureClient::ExitCode(run) != 0);

    const auto reports = [&run](const std::string &test,
                                const std::string &message) {
        std::size_t count = 0;
        for (const auto &attempt : run.Test(test)["attempts"].Items())
        {
            for (const auto &assertion : attempt["assertions"].Items())
            {
                if (assertion["message"].AsString().find(message)
                    != std::string::npos)
                {
                    ++count;
                }
            }
        }
        return count;
    };
    for (const char *name : { "lifecycle failed check",
                              "lifecycle destructor throws",
                              "lifecycle after each throws",
                              "lifecycle persistent after each throws",
                              "lifecycle set up asserts",
                              "lifecycle tear down throws" })
    {
        INFO(name);
        CHECK(run.Test(name)["outcome"].AsString() == "failed");
    }
    CHECK(run.output.find("verdict: 1") != std::string::npos);
    CHECK(reports("lifecycle destructor throws", "destructor boom") == 1);
    CHECK(reports("lifecycle after each throws", "after-each boom") == 1);
    CHECK(reports("lifecycle persistent after each throws",
                  "persistent after-each boom")
          == 1);
    CHECK(reports("lifecycle tear down throws", "tear-down boom") == 1);
}

namespace
{
    struct CountsRuns : LifecycleFixture
    {
        void
        BeforeEachRun() override
        {
            ++before;
        }

        int before = 0;
    };
} // namespace

// The hooks belong to the runs, one for each path to a leaf section, not to
// each section a run enters.
CATCH3_PERSISTENT_FIXTURE_TEST_CASE(
    CountsRuns,
    "fixture hooks run once for each run, not for each nested section",
    "[progmasoft][fixture]")
{
    CHECK(before == static_cast<int>(RunCount()));
    SECTION("outer")
    {
        SECTION("first leaf")
        {
            CHECK(before == 1);
        }
        SECTION("second leaf")
        {
            CHECK(before == 2);
        }
    }
}
