// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Interfaces/IResultCapture.hpp>
#include <Progmasoft/Catch3/Interfaces/ITestInvoker.hpp>
#include <Progmasoft/Catch3/Internal/AssertionHandler.hpp>
#include <Progmasoft/Catch3/Internal/CompilerCapabilities.hpp>
#include <Progmasoft/Catch3/Internal/Context.hpp>
#include <Progmasoft/Catch3/Internal/PreprocessorRemoveParens.hpp>
#include <Progmasoft/Catch3/Internal/SourceLineInfo.hpp>
#include <Progmasoft/Catch3/Internal/TestFailureException.hpp>
#include <Progmasoft/Catch3/Internal/TestRegistry.hpp>
#include <Progmasoft/Catch3/Internal/UniqueName.hpp>
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// Test fixture lifecycle extensions beyond constructors and destructors:
//
// - `ResourceScope`: owns resources (`Own`, `OwnWithDeleter`) and teardown
//   callbacks (`OnTeardown`), releasing them in strict reverse (LIFO) order
//   even if an earlier cleanup step throws.
// - `LifecycleFixture`: base class providing `SetUp`, `TearDown`,
//   `BeforeSection`, `AfterSection`, LIFO resource management, `TestFailed()`,
//   and `AttemptCount()`.
// - `CATCH3_FIXTURE_TEST_CASE` and `CATCH3_PERSISTENT_FIXTURE_TEST_CASE`:
//   register tests that drive the full lifecycle on every run, section,
//   failure, skip, and retry.

namespace Progmasoft::Catch3
{
    namespace Detail
    {
        template<typename Derived>
        class PersistentLifecycleFixtureInvoker;

        template<typename T, typename = void>
        struct HasSetUp: std::false_type
        {
        };
        template<typename T>
        struct HasSetUp<T, std::void_t<decltype(std::declval<T &>().SetUp())>>
            : std::true_type
        {
        };

        template<typename T, typename = void>
        struct HasTearDown: std::false_type
        {
        };
        template<typename T>
        struct HasTearDown<
            T,
            std::void_t<decltype(std::declval<T &>().TearDown())>>
            : std::true_type
        {
        };

        template<typename T, typename = void>
        struct HasBeforeSection: std::false_type
        {
        };
        template<typename T>
        struct HasBeforeSection<
            T,
            std::void_t<decltype(std::declval<T &>().BeforeSection())>>
            : std::true_type
        {
        };

        template<typename T, typename = void>
        struct HasAfterSection: std::false_type
        {
        };
        template<typename T>
        struct HasAfterSection<
            T,
            std::void_t<decltype(std::declval<T &>().AfterSection())>>
            : std::true_type
        {
        };

        [[nodiscard]] inline bool
        InActiveTestCase() noexcept
        {
            const auto *capture = Catch::getCurrentContext().getResultCapture();
            return capture != nullptr && !capture->getCurrentTestName().empty();
        }

        inline void
        ReportFixtureTeardownFailure(const Catch::SourceLineInfo &line,
                                     std::string message) noexcept
        {
            if (!InActiveTestCase())
            {
                return;
            }
            CATCH_TRY
            {
                Catch::AssertionHandler handler(
                    "CATCH3_FIXTURE_TEARDOWN",
                    line,
                    "fixture teardown",
                    Catch::ResultDisposition::ContinueOnFailure);
                handler.handleMessage(Catch::ResultWas::ExplicitFailure,
                                      std::move(message));
                handler.complete();
            }
            CATCH_CATCH_ALL
            {}
        }
    } // namespace Detail

    /// Owns resources and teardown callbacks and releases them in strict
    /// reverse (LIFO) order. Every registered step runs even when an earlier
    /// teardown step throws.
    class ResourceScope final
    {
    public:
        explicit ResourceScope(
            const Catch::SourceLineInfo &line = CATCH_INTERNAL_LINEINFO) noexcept
            : line_(line)
        {}

        ResourceScope(const ResourceScope &) = delete;
        ResourceScope &
        operator=(const ResourceScope &) = delete;

        ResourceScope(ResourceScope &&other) noexcept
            : line_(other.line_)
            , cleanups_(std::move(other.cleanups_))
        {
            other.cleanups_.clear();
        }

        ResourceScope &
        operator=(ResourceScope &&other) noexcept
        {
            if (this != &other)
            {
                ReportAndDrain();
                line_ = other.line_;
                cleanups_ = std::move(other.cleanups_);
                other.cleanups_.clear();
            }
            return *this;
        }

        ~ResourceScope()
        {
            ReportAndDrain();
        }

        /// Registers `cleanup` to run in LIFO order when the scope drains.
        void
        OnTeardown(std::function<void()> cleanup)
        {
            if (!cleanup)
            {
                throw std::invalid_argument(
                    "ResourceScope::OnTeardown: cleanup must not be empty");
            }
            cleanups_.push_back(std::move(cleanup));
        }

        /// Constructs a `T` owned by this scope and destroys it at its exact
        /// LIFO position during teardown. Supports non-copyable and
        /// non-movable types.
        template<typename T, typename... Args>
        T &
        Own(Args &&...args)
        {
            auto holder = std::make_shared<std::unique_ptr<T>>(
                std::make_unique<T>(std::forward<Args>(args)...));
            T &reference = **holder;
            cleanups_.emplace_back([holder]() mutable {
                (*holder).reset();
            });
            return reference;
        }

        /// Takes ownership of `resource` together with a custom `deleter`
        /// invoked as `deleter(resource)` at its exact LIFO position during
        /// teardown.
        template<typename T, typename Deleter>
        T &
        OwnWithDeleter(T resource, Deleter &&deleter)
        {
            using StoredDeleter = std::decay_t<Deleter>;
            struct Pair final
            {
                std::unique_ptr<T> Value;
                StoredDeleter Release;
            };
            auto holder = std::make_shared<Pair>(Pair{
                std::make_unique<T>(std::move(resource)),
                std::forward<Deleter>(deleter) });
            T &reference = *holder->Value;
            cleanups_.emplace_back([holder]() mutable {
                auto owned = std::move(holder->Value);
                if (owned != nullptr)
                {
                    holder->Release(*owned);
                }
            });
            return reference;
        }

        /// Number of pending teardown steps.
        [[nodiscard]] std::size_t
        Size() const noexcept
        {
            return cleanups_.size();
        }

        /// Whether no teardown steps remain.
        [[nodiscard]] bool
        Empty() const noexcept
        {
            return cleanups_.empty();
        }

        /// Runs all registered teardown steps in strict LIFO order, catching
        /// exceptions so remaining steps still execute, and returns any error
        /// messages recorded.
        [[nodiscard]] std::vector<std::string>
        Drain() noexcept
        {
            std::vector<std::string> errors;
            while (!cleanups_.empty())
            {
                auto step = std::move(cleanups_.back());
                cleanups_.pop_back();
                try
                {
                    step();
                }
                catch (const std::exception &ex)
                {
                    errors.emplace_back(ex.what());
                }
                catch (...)
                {
                    errors.emplace_back(
                        "unknown exception during fixture teardown");
                }
            }
            return errors;
        }

    private:
        void
        ReportAndDrain() noexcept
        {
            const auto errors = Drain();
            for (const auto &message : errors)
            {
                Detail::ReportFixtureTeardownFailure(line_, message);
            }
        }

        Catch::SourceLineInfo line_;
        std::vector<std::function<void()>> cleanups_;
    };

    /// Base class for Catch3 fixtures with explicit lifecycle hooks and
    /// deterministic LIFO resource release.
    ///
    /// Subclasses define any subset of `SetUp()`, `TearDown()`,
    /// `BeforeSection()`, and `AfterSection()` as ordinary member functions;
    /// each present hook is invoked automatically at the corresponding phase.
    class LifecycleFixture
    {
    public:
        LifecycleFixture() = default;
        LifecycleFixture(const LifecycleFixture &) = delete;
        LifecycleFixture &
        operator=(const LifecycleFixture &) = delete;
        ~LifecycleFixture() = default;

        /// Registers `cleanup` to run in LIFO order after `TearDown`.
        void
        OnTeardown(std::function<void()> cleanup)
        {
            resources_.OnTeardown(std::move(cleanup));
        }

        /// Constructs a `T` owned by this fixture and destroys it in strict
        /// LIFO order after `TearDown`.
        template<typename T, typename... Args>
        T &
        Own(Args &&...args)
        {
            return resources_.Own<T>(std::forward<Args>(args)...);
        }

        /// Takes ownership of `resource` with a custom `deleter` invoked in
        /// strict LIFO order after `TearDown`.
        template<typename T, typename Deleter>
        T &
        OwnWithDeleter(T resource, Deleter &&deleter)
        {
            return resources_.OwnWithDeleter(std::move(resource),
                                             std::forward<Deleter>(deleter));
        }

        /// Number of pending teardown steps registered on this fixture.
        [[nodiscard]] std::size_t
        TeardownCount() const noexcept
        {
            return resources_.Size();
        }

        /// Whether `SetUp` ran to completion.
        [[nodiscard]] bool
        SetUpCompleted() const noexcept
        {
            return setUpCompleted_;
        }

        /// Whether the test or setup failed (by fatal assertion, exception, or
        /// `MarkFailed()`).
        [[nodiscard]] bool
        TestFailed() const noexcept
        {
            return failed_;
        }

        /// How many times the test body has been entered on this fixture.
        [[nodiscard]] std::size_t
        AttemptCount() const noexcept
        {
            return attempts_;
        }

        /// Error messages raised during `TearDown` or LIFO resource release.
        [[nodiscard]] const std::vector<std::string> &
        TeardownErrors() const noexcept
        {
            return teardownErrors_;
        }

        /// Marks the current run as failed; useful in custom helpers.
        void
        MarkFailed() noexcept
        {
            failed_ = true;
        }

        /// Releases all owned resources and teardown callbacks immediately in
        /// strict LIFO order, returning any error messages raised.
        [[nodiscard]] std::vector<std::string>
        DrainResources() noexcept
        {
            return resources_.Drain();
        }

        /// Runs `SetUp`, `body`, `TearDown`, and LIFO cleanup on `fixture`.
        /// Exposed so unit tests and custom harnesses can drive the lifecycle
        /// directly.
        template<typename Derived, typename Body>
        static void
        RunLifecycle(
            Derived &fixture,
            Body &&body,
            const Catch::SourceLineInfo &line = CATCH_INTERNAL_LINEINFO)
        {
            static_assert(
                std::is_base_of_v<LifecycleFixture, Derived>,
                "LifecycleFixture::RunLifecycle requires a class derived from "
                "Progmasoft::Catch3::LifecycleFixture");
            std::exception_ptr pending;
            try
            {
                if constexpr (Detail::HasSetUp<Derived>::value)
                {
                    fixture.SetUp();
                }
                fixture.setUpCompleted_ = true;
            }
            catch (const Catch::TestSkipException &)
            {
                pending = std::current_exception();
            }
            catch (...)
            {
                fixture.failed_ = true;
                pending = std::current_exception();
            }

            if (pending == nullptr)
            {
                ++fixture.attempts_;
                try
                {
                    std::forward<Body>(body)();
                }
                catch (const Catch::TestSkipException &)
                {
                    pending = std::current_exception();
                }
                catch (...)
                {
                    fixture.failed_ = true;
                    pending = std::current_exception();
                }
            }

            if (fixture.setUpCompleted_)
            {
                try
                {
                    if constexpr (Detail::HasTearDown<Derived>::value)
                    {
                        fixture.TearDown();
                    }
                }
                catch (const std::exception &ex)
                {
                    fixture.teardownErrors_.emplace_back(ex.what());
                }
                catch (...)
                {
                    fixture.teardownErrors_.emplace_back(
                        "unknown exception in TearDown");
                }
            }

            fixture.DrainAndRecord();
            fixture.ReportTeardownErrors(line);

            if (pending != nullptr)
            {
                std::rethrow_exception(pending);
            }
            if (!Detail::InActiveTestCase() && !fixture.teardownErrors_.empty())
            {
                throw std::runtime_error(fixture.teardownErrors_.front());
            }
        }

    protected:
        void
        RecordTeardownError(std::string message)
        {
            teardownErrors_.push_back(std::move(message));
        }

        void
        DrainAndRecord() noexcept
        {
            auto errors = resources_.Drain();
            for (auto &message : errors)
            {
                teardownErrors_.push_back(std::move(message));
            }
        }

        void
        ReportTeardownErrors(const Catch::SourceLineInfo &line) const noexcept
        {
            for (const auto &message : teardownErrors_)
            {
                Detail::ReportFixtureTeardownFailure(line, message);
            }
        }

    private:
        template<typename Derived>
        friend class Detail::PersistentLifecycleFixtureInvoker;

        ResourceScope resources_;
        bool setUpCompleted_ = false;
        bool failed_ = false;
        std::size_t attempts_ = 0;
        std::vector<std::string> teardownErrors_;
    };

    namespace Detail
    {
        template<typename Derived>
        class LifecycleFixtureInvoker final: public Catch::ITestInvoker
        {
        public:
            explicit constexpr LifecycleFixtureInvoker(
                Catch::SourceLineInfo line) noexcept
                : line_(line)
            {}

            void
            invoke() const override
            {
                static_assert(
                    std::is_base_of_v<LifecycleFixture, Derived>,
                    "CATCH3_FIXTURE_TEST_CASE requires a fixture derived from "
                    "Progmasoft::Catch3::LifecycleFixture");
                Derived fixture;
                LifecycleFixture::RunLifecycle(
                    fixture,
                    [&fixture] {
                        fixture.Catch3FixtureTestBody();
                    },
                    line_);
            }

        private:
            Catch::SourceLineInfo line_;
        };

        template<typename Derived>
        class PersistentLifecycleFixtureInvoker final
            : public Catch::ITestInvoker
        {
        public:
            explicit constexpr PersistentLifecycleFixtureInvoker(
                Catch::SourceLineInfo line) noexcept
                : line_(line)
            {}

            void
            prepareTestCase() override
            {
                static_assert(
                    std::is_base_of_v<LifecycleFixture, Derived>,
                    "CATCH3_PERSISTENT_FIXTURE_TEST_CASE requires a fixture "
                    "derived from Progmasoft::Catch3::LifecycleFixture");
                fixture_.reset();
                setupException_ = nullptr;
                setupTeardownErrors_.clear();
                try
                {
                    fixture_ = std::make_unique<Derived>();
                    if constexpr (HasSetUp<Derived>::value)
                    {
                        fixture_->SetUp();
                    }
                    fixture_->setUpCompleted_ = true;
                }
                catch (const Catch::TestSkipException &)
                {
                    setupException_ = std::current_exception();
                    DrainFailedSetup();
                }
                catch (...)
                {
                    setupException_ = std::current_exception();
                    if (fixture_ != nullptr)
                    {
                        fixture_->failed_ = true;
                    }
                    DrainFailedSetup();
                }
            }

            void
            invoke() const override
            {
                for (const auto &message : setupTeardownErrors_)
                {
                    ReportFixtureTeardownFailure(line_, message);
                }
                if (setupException_ != nullptr)
                {
                    std::rethrow_exception(setupException_);
                }

                ++fixture_->attempts_;
                bool sectionStarted = false;
                std::exception_ptr pending;
                try
                {
                    if constexpr (HasBeforeSection<Derived>::value)
                    {
                        fixture_->BeforeSection();
                    }
                    sectionStarted = true;
                    fixture_->Catch3FixtureTestBody();
                }
                catch (const Catch::TestSkipException &)
                {
                    pending = std::current_exception();
                }
                catch (...)
                {
                    fixture_->failed_ = true;
                    pending = std::current_exception();
                }

                if (sectionStarted)
                {
                    try
                    {
                        if constexpr (HasAfterSection<Derived>::value)
                        {
                            fixture_->AfterSection();
                        }
                    }
                    catch (const std::exception &ex)
                    {
                        fixture_->RecordTeardownError(ex.what());
                        ReportFixtureTeardownFailure(line_, ex.what());
                    }
                    catch (...)
                    {
                        const std::string message
                            = "unknown exception in AfterSection";
                        fixture_->RecordTeardownError(message);
                        ReportFixtureTeardownFailure(line_, message);
                    }
                }

                if (pending != nullptr)
                {
                    std::rethrow_exception(pending);
                }
            }

            void
            tearDownTestCase() override
            {
                if (fixture_ != nullptr)
                {
                    if (fixture_->setUpCompleted_)
                    {
                        try
                        {
                            if constexpr (HasTearDown<Derived>::value)
                            {
                                fixture_->TearDown();
                            }
                        }
                        catch (const std::exception &ex)
                        {
                            fixture_->RecordTeardownError(ex.what());
                        }
                        catch (...)
                        {
                            fixture_->RecordTeardownError(
                                "unknown exception in TearDown");
                        }
                    }
                    fixture_->DrainAndRecord();
                    fixture_->ReportTeardownErrors(line_);
                    fixture_.reset();
                }
                setupException_ = nullptr;
                setupTeardownErrors_.clear();
            }

        private:
            void
            DrainFailedSetup() noexcept
            {
                if (fixture_ != nullptr)
                {
                    fixture_->DrainAndRecord();
                    setupTeardownErrors_ = fixture_->teardownErrors_;
                    fixture_.reset();
                }
            }

            Catch::SourceLineInfo line_;
            std::unique_ptr<Derived> fixture_;
            std::exception_ptr setupException_;
            std::vector<std::string> setupTeardownErrors_;
        };

        template<typename Derived>
        [[nodiscard]] std::unique_ptr<Catch::ITestInvoker>
        MakeLifecycleFixtureInvoker()
        {
            return std::make_unique<LifecycleFixtureInvoker<Derived>>(
                Derived::Catch3FixtureLine());
        }

        template<typename Derived>
        [[nodiscard]] std::unique_ptr<Catch::ITestInvoker>
        MakePersistentLifecycleFixtureInvoker()
        {
            return std::make_unique<PersistentLifecycleFixtureInvoker<Derived>>(
                Derived::Catch3FixtureLine());
        }
    } // namespace Detail
} // namespace Progmasoft::Catch3

#if defined(CATCH_CONFIG_DISABLE)
#    define CATCH3_FIXTURE_TEST_CASE(ClassName, ...)                           \
        INTERNAL_CATCH_TESTCASE_METHOD_NO_REGISTRATION(                        \
            INTERNAL_CATCH_UNIQUE_NAME(CATCH3_INTERNAL_FIXTURE_TEST_),         \
            ClassName)
#    define CATCH3_PERSISTENT_FIXTURE_TEST_CASE(ClassName, ...)                \
        INTERNAL_CATCH_TESTCASE_METHOD_NO_REGISTRATION(                        \
            INTERNAL_CATCH_UNIQUE_NAME(CATCH3_INTERNAL_PERSISTENT_TEST_),      \
            ClassName)
#else
#    define CATCH3_INTERNAL_FIXTURE_TEST_CASE2(TestName, ClassName, ...)       \
        CATCH_INTERNAL_START_WARNINGS_SUPPRESSION                              \
        CATCH_INTERNAL_SUPPRESS_GLOBALS_WARNINGS                               \
        CATCH_INTERNAL_SUPPRESS_UNUSED_VARIABLE_WARNINGS                       \
        namespace                                                              \
        {                                                                      \
            struct TestName final: INTERNAL_CATCH_REMOVE_PARENS(ClassName)     \
            {                                                                  \
                static constexpr Catch::SourceLineInfo                         \
                Catch3FixtureLine() noexcept                                   \
                {                                                              \
                    return CATCH_INTERNAL_LINEINFO;                            \
                }                                                              \
                void                                                           \
                Catch3FixtureTestBody();                                       \
            };                                                                 \
            const Catch::AutoReg INTERNAL_CATCH_UNIQUE_NAME(autoRegistrar)(    \
                &::Progmasoft::Catch3::Detail::MakeLifecycleFixtureInvoker<    \
                    TestName>,                                                 \
                CATCH_INTERNAL_LINEINFO,                                       \
                #ClassName##_catch_sr,                                         \
                Catch::NameAndTags{ __VA_ARGS__ }); /* NOLINT */               \
        }                                                                      \
        CATCH_INTERNAL_STOP_WARNINGS_SUPPRESSION                               \
        void TestName::Catch3FixtureTestBody()

/// Registers a test case using a `LifecycleFixture` subclass, running `SetUp`,
/// the test body, `TearDown`, and LIFO resource release for every section.
#    define CATCH3_FIXTURE_TEST_CASE(ClassName, ...)                           \
        CATCH3_INTERNAL_FIXTURE_TEST_CASE2(                                    \
            INTERNAL_CATCH_UNIQUE_NAME(CATCH3_INTERNAL_FIXTURE_TEST_),         \
            ClassName,                                                         \
            __VA_ARGS__)

#    define CATCH3_INTERNAL_PERSISTENT_FIXTURE_TEST_CASE2(                     \
        TestName, ClassName, ...)                                              \
        CATCH_INTERNAL_START_WARNINGS_SUPPRESSION                              \
        CATCH_INTERNAL_SUPPRESS_GLOBALS_WARNINGS                               \
        CATCH_INTERNAL_SUPPRESS_UNUSED_VARIABLE_WARNINGS                       \
        namespace                                                              \
        {                                                                      \
            struct TestName final: INTERNAL_CATCH_REMOVE_PARENS(ClassName)     \
            {                                                                  \
                static constexpr Catch::SourceLineInfo                         \
                Catch3FixtureLine() noexcept                                   \
                {                                                              \
                    return CATCH_INTERNAL_LINEINFO;                            \
                }                                                              \
                void                                                           \
                Catch3FixtureTestBody();                                       \
            };                                                                 \
            const Catch::AutoReg INTERNAL_CATCH_UNIQUE_NAME(autoRegistrar)(    \
                &::Progmasoft::Catch3::Detail::                                \
                    MakePersistentLifecycleFixtureInvoker<TestName>,           \
                CATCH_INTERNAL_LINEINFO,                                       \
                #ClassName##_catch_sr,                                         \
                Catch::NameAndTags{ __VA_ARGS__ }); /* NOLINT */               \
        }                                                                      \
        CATCH_INTERNAL_STOP_WARNINGS_SUPPRESSION                               \
        void TestName::Catch3FixtureTestBody()

/// Registers a test case whose `LifecycleFixture` persists across `SECTION`s:
/// `SetUp` runs once before the first section, `BeforeSection` and
/// `AfterSection` wrap each section, and `TearDown` plus LIFO resource release
/// run once after all sections complete.
#    define CATCH3_PERSISTENT_FIXTURE_TEST_CASE(ClassName, ...)                \
        CATCH3_INTERNAL_PERSISTENT_FIXTURE_TEST_CASE2(                         \
            INTERNAL_CATCH_UNIQUE_NAME(CATCH3_INTERNAL_PERSISTENT_TEST_),      \
            ClassName,                                                         \
            __VA_ARGS__)
#endif
