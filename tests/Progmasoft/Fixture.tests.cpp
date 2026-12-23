// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Progmasoft/Catch3/Fixture.hpp>
#include <Progmasoft/Catch3/IsolatedFilesystem.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>

#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using Progmasoft::Catch3::IsolatedFilesystem;
using Progmasoft::Catch3::LifecycleFixture;
using Progmasoft::Catch3::ResourceScope;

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
        SetUp()
        {
            events.emplace_back("setup");
            first = &Own<TrackedResource>(events, "first");
            OnTeardown([this] {
                events.emplace_back("hook");
            });
            second = &Own<TrackedResource>(events, "second");
        }

        void
        TearDown()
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
        SetUp()
        {
            events.emplace_back("setup:start");
            Own<TrackedResource>(events, "partial");
            OnTeardown([this] {
                events.emplace_back("partial-hook");
            });
            throw std::runtime_error("setup boom");
        }

        void
        TearDown()
        {
            events.emplace_back("teardown-must-not-run");
        }

        std::vector<std::string> events;
    };

    class ThrowingTearDownFixture: public LifecycleFixture
    {
    public:
        void
        SetUp()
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
        TearDown()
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
        SetUp()
        {
            workspace = &Own<IsolatedFilesystem>("fixture-");
            workspace->WriteFile("seed.txt", "initial");
            ++setupCount;
        }

        void
        TearDown()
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
        SetUp()
        {
            ++setupRuns;
            sharedLog.emplace_back("setup");
            workspace = &Own<IsolatedFilesystem>("persistent-");
            workspace->WriteFile("shared.txt", "ready");
        }

        void
        BeforeSection()
        {
            sharedLog.emplace_back("before:" + std::to_string(AttemptCount()));
        }

        void
        AfterSection()
        {
            sharedLog.emplace_back("after:" + std::to_string(AttemptCount()));
        }

        void
        TearDown()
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
        CHECK(fixture.AttemptCount() == 1);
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
    CHECK(fixture.AttemptCount() == 0);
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
    CHECK(AttemptCount() == 1);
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
        CHECK(AttemptCount() == 1);
        CHECK(workspace->ReadFile("shared.txt") == "ready");
        workspace->WriteFile("shared.txt", "updated");
        CHECK(sharedLog
              == std::vector<std::string>{ "setup", "before:1" });
    }

    SECTION("second section sees shared state and prior AfterSection")
    {
        CHECK(AttemptCount() == 2);
        CHECK(workspace->ReadFile("shared.txt") == "updated");
        CHECK(sharedLog
              == std::vector<std::string>{
                  "setup", "before:1", "after:1", "before:2" });
    }
}
