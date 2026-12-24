// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Interfaces/IRegistryHub.hpp>
#include <Progmasoft/Catch3/Interfaces/IResultCapture.hpp>
#include <Progmasoft/Catch3/Interfaces/ITestInvoker.hpp>
#include <Progmasoft/Catch3/Internal/AssertionHandler.hpp>
#include <Progmasoft/Catch3/Internal/CompilerCapabilities.hpp>
#include <Progmasoft/Catch3/Internal/Context.hpp>
#include <Progmasoft/Catch3/Internal/Enforce.hpp>
#include <Progmasoft/Catch3/Internal/PreprocessorRemoveParens.hpp>
#include <Progmasoft/Catch3/Internal/SourceLineInfo.hpp>
#include <Progmasoft/Catch3/Internal/TestFailureException.hpp>
#include <Progmasoft/Catch3/Internal/TestRegistry.hpp>
#include <Progmasoft/Catch3/Internal/UniqueName.hpp>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// Test fixtures with a lifecycle beyond the constructor and destructor:
//
// - `ResourceScope` owns resources (`Own`, `OwnWithDeleter`) and teardown
//   callbacks (`OnTeardown`) and releases them in reverse order, every one even
//   when an earlier one throws.
// - `LifecycleFixture` has the hooks `SetUp`, `BeforeEachRun`, `AfterEachRun`
//   and `TearDown`, its own `ResourceScope`, `TestFailed()` and `RunCount()`.
// - `CATCH3_FIXTURE_TEST_CASE` and `CATCH3_PERSISTENT_FIXTURE_TEST_CASE`
//   register test cases that use them.
//
// A test case with sections runs once for every path to a leaf section; a run
// enters the sections on its path. CATCH3_FIXTURE_TEST_CASE makes a new
// fixture for every run. CATCH3_PERSISTENT_FIXTURE_TEST_CASE keeps one for the
// whole test case: SetUp before the first run, BeforeEachRun and AfterEachRun
// around each run (not around each SECTION), TearDown after the last.
//
// A failed assertion, an exception and SKIP() end a run; the hooks that pair
// with the ones that ran still run. A crash, such as a segmentation fault,
// runs nothing.

namespace Canonique::Catch3
{
    namespace Detail
    {
        template<typename Derived>
        class PersistentLifecycleFixtureInvoker;

        [[nodiscard]] inline bool
        InActiveTestCase() noexcept
        {
            const auto *capture = Catch::getCurrentContext().getResultCapture();
            return capture != nullptr && !capture->getCurrentTestName().empty();
        }

        [[nodiscard]] inline std::uint64_t
        FailedAssertionCount() noexcept
        {
            const auto *capture = Catch::getCurrentContext().getResultCapture();
            return capture != nullptr ? capture->getFailedAssertionCount() : 0;
        }

        /// Runs one teardown step and returns what went wrong with it. A
        /// failed assertion or SKIP() in the step has already been reported.
        template<typename Step>
        [[nodiscard]] std::optional<std::string>
        RunTeardownStep(Step &&step) noexcept
        {
            std::optional<std::string> problem;
            CATCH_TRY
            {
                std::forward<Step>(step)();
            }
            CATCH_CATCH_ANON(const Catch::TestFailureException &)
            {}
            CATCH_CATCH_ANON(const Catch::TestSkipException &)
            {}
            CATCH_CATCH_ALL
            {
                problem = Catch::translateActiveException();
            }
            return problem;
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
        /// Failures of the steps run by the destructor are reported at `line`,
        /// by default the place that makes the scope.
        explicit ResourceScope(
            const Catch::SourceLineInfo &line = Catch::SourceLineInfo(
                __builtin_FILE(),
                static_cast<std::size_t>(__builtin_LINE()))) noexcept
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
                Catch::throw_exception(std::invalid_argument(
                    "ResourceScope::OnTeardown: cleanup must not be empty"));
            }
            cleanups_.push_back(std::move(cleanup));
        }

        /// Constructs a `T` owned by this scope and destroys it at its exact
        /// LIFO position during teardown. Supports non-copyable and
        /// non-movable types. A destructor that throws is a teardown error.
        template<typename T, typename... Args>
        T &
        Own(Args &&...args)
        {
            auto holder = std::make_shared<std::unique_ptr<T>>(
                std::make_unique<T>(std::forward<Args>(args)...));
            T &reference = **holder;
            cleanups_.emplace_back([holder] {
                // unique_ptr::reset() would terminate on a destructor that
                // throws; delete frees the memory and lets it out.
                delete holder->release();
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
            auto holder = std::make_shared<Pair>(
                Pair{ std::make_unique<T>(std::move(resource)),
                      std::forward<Deleter>(deleter) });
            T &reference = *holder->Value;
            cleanups_.emplace_back([holder]() mutable {
                auto owned = std::move(holder->Value);
                if (owned != nullptr)
                {
                    holder->Release(*owned);
                    delete owned.release();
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

        /// Runs all teardown steps in reverse order, each one even when an
        /// earlier one throws, and returns the messages of what they threw.
        [[nodiscard]] std::vector<std::string>
        Drain() noexcept
        {
            std::vector<std::string> errors;
            while (!cleanups_.empty())
            {
                auto step = std::move(cleanups_.back());
                cleanups_.pop_back();
                if (auto error = Detail::RunTeardownStep(step))
                {
                    errors.push_back(std::move(*error));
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

    /// Base class of fixtures with lifecycle hooks and resources released in
    /// reverse order. Override any of `SetUp()`, `BeforeEachRun()`,
    /// `AfterEachRun()` and `TearDown()`.
    ///
    /// The members of a subclass are destroyed before the base releases its
    /// resources. The test case macros and RunLifecycle release them first;
    /// code that drives a fixture by hand calls DrainResources() itself when a
    /// teardown callback uses a member.
    class LifecycleFixture
    {
    public:
        LifecycleFixture() = default;
        LifecycleFixture(const LifecycleFixture &) = delete;
        LifecycleFixture &
        operator=(const LifecycleFixture &) = delete;
        virtual ~LifecycleFixture() = default;

        /// Runs first; if it fails, nothing else runs but the release of the
        /// resources it took.
        virtual void
        SetUp()
        {}

        /// Runs before each run of the test body.
        virtual void
        BeforeEachRun()
        {}

        /// Runs after each run whose BeforeEachRun() completed.
        virtual void
        AfterEachRun()
        {}

        /// Runs last, when SetUp() completed, before the resources are
        /// released.
        virtual void
        TearDown()
        {}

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

        /// Whether anything failed since this fixture started: an assertion,
        /// fatal or not, an exception, a teardown step or MarkFailed(). SKIP()
        /// is not a failure.
        [[nodiscard]] bool
        TestFailed() const noexcept
        {
            return failed_
                   || (failuresAtStart_
                       && Detail::FailedAssertionCount() > *failuresAtStart_);
        }

        /// The number of the current run, from 1, already in BeforeEachRun().
        [[nodiscard]] std::size_t
        RunCount() const noexcept
        {
            return runs_;
        }

        /// Messages of what `AfterEachRun`, `TearDown` and the release of
        /// resources threw.
        [[nodiscard]] const std::vector<std::string> &
        TeardownErrors() const noexcept
        {
            return teardownErrors_;
        }

        /// Marks the test as failed for `TestFailed()`.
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

        /// Runs the whole lifecycle once on `fixture`: `SetUp`,
        /// `BeforeEachRun`, `body`, `AfterEachRun`, `TearDown` and the release
        /// of the resources. Teardown errors are reported to the running test
        /// case; without one the first is thrown.
        template<typename Derived, typename Body>
        static void
        RunLifecycle(Derived &fixture,
                     Body &&body,
                     const Catch::SourceLineInfo &line = Catch::SourceLineInfo(
                         __builtin_FILE(),
                         static_cast<std::size_t>(__builtin_LINE())))
        {
            static_assert(
                std::is_base_of_v<LifecycleFixture, Derived>,
                "LifecycleFixture::RunLifecycle requires a class derived from "
                "Canonique::Catch3::LifecycleFixture");
            LifecycleFixture &base = fixture;
            std::exception_ptr pending = base.Start();
            if (pending == nullptr)
            {
                pending = base.Run(std::forward<Body>(body), line);
            }
            base.Finish(line);

            if (pending != nullptr)
            {
                std::rethrow_exception(pending);
            }
            if (!Detail::InActiveTestCase() && !base.teardownErrors_.empty())
            {
                Catch::throw_exception(
                    std::runtime_error(base.teardownErrors_.front()));
            }
        }

    private:
        template<typename Derived>
        friend class Detail::PersistentLifecycleFixtureInvoker;

        /// Runs `step`, returning the exception that left it.
        template<typename Step>
        [[nodiscard]] std::exception_ptr
        Attempt(Step &&step) noexcept
        {
            CATCH_TRY
            {
                std::forward<Step>(step)();
            }
            CATCH_CATCH_ANON(const Catch::TestSkipException &)
            {
                return std::current_exception();
            }
            CATCH_CATCH_ALL
            {
                failed_ = true;
                return std::current_exception();
            }
            return nullptr;
        }

        /// SetUp(); on failure the resources are released at once.
        [[nodiscard]] std::exception_ptr
        Start() noexcept
        {
            setUpCompleted_ = false;
            failed_ = false;
            teardownErrors_.clear();
            reportedErrors_ = 0;
            failuresAtStart_ = Detail::FailedAssertionCount();
            auto pending = Attempt([this] {
                SetUp();
            });
            setUpCompleted_ = pending == nullptr;
            return pending;
        }

        /// One run of the body between BeforeEachRun() and AfterEachRun().
        template<typename Body>
        [[nodiscard]] std::exception_ptr
        Run(Body &&body, const Catch::SourceLineInfo &line) noexcept
        {
            ++runs_;
            auto pending = Attempt([this] {
                BeforeEachRun();
            });
            if (pending == nullptr)
            {
                pending = Attempt(std::forward<Body>(body));
                Teardown([this] {
                    AfterEachRun();
                });
                ReportTeardownErrors(line);
            }
            return pending;
        }

        /// TearDown() when SetUp() completed, and the release of resources.
        void
        Finish(const Catch::SourceLineInfo &line) noexcept
        {
            if (setUpCompleted_)
            {
                Teardown([this] {
                    TearDown();
                });
            }
            for (auto &message : resources_.Drain())
            {
                failed_ = true;
                teardownErrors_.push_back(std::move(message));
            }
            ReportTeardownErrors(line);
            failed_ = TestFailed();
            failuresAtStart_.reset();
        }

        template<typename Step>
        void
        Teardown(Step &&step) noexcept
        {
            if (auto error = Detail::RunTeardownStep(std::forward<Step>(step)))
            {
                failed_ = true;
                teardownErrors_.push_back(std::move(*error));
            }
        }

        /// Reports the errors that are not reported yet.
        void
        ReportTeardownErrors(const Catch::SourceLineInfo &line) noexcept
        {
            for (; reportedErrors_ < teardownErrors_.size(); ++reportedErrors_)
            {
                Detail::ReportFixtureTeardownFailure(
                    line,
                    teardownErrors_[reportedErrors_]);
            }
        }

        ResourceScope resources_;
        bool setUpCompleted_ = false;
        bool failed_ = false;
        std::optional<std::uint64_t> failuresAtStart_;
        std::size_t runs_ = 0;
        std::size_t reportedErrors_ = 0;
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
                    "Canonique::Catch3::LifecycleFixture");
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

            /// Makes the fixture and runs SetUp(), before the first run. What
            /// fails here is thrown again by the run, so that it is reported
            /// as part of the test case.
            void
            prepareTestCase() override
            {
                static_assert(
                    std::is_base_of_v<LifecycleFixture, Derived>,
                    "CATCH3_PERSISTENT_FIXTURE_TEST_CASE requires a fixture "
                    "derived from Canonique::Catch3::LifecycleFixture");
                fixture_.reset();
                setupException_ = nullptr;
                CATCH_TRY
                {
                    fixture_ = std::make_unique<Derived>();
                }
                CATCH_CATCH_ALL
                {
                    setupException_ = std::current_exception();
                }
                if (fixture_ == nullptr)
                {
                    return;
                }
                LifecycleFixture &base = *fixture_;
                setupException_ = base.Start();
                if (setupException_ != nullptr)
                {
                    base.Finish(line_);
                    fixture_.reset();
                }
            }

            void
            invoke() const override
            {
                if (setupException_ != nullptr)
                {
                    std::rethrow_exception(setupException_);
                }

                LifecycleFixture &base = *fixture_;
                const auto pending = base.Run(
                    [this] {
                        fixture_->Catch3FixtureTestBody();
                    },
                    line_);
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
                    static_cast<LifecycleFixture &>(*fixture_).Finish(line_);
                    fixture_.reset();
                }
                setupException_ = nullptr;
            }

        private:
            Catch::SourceLineInfo line_;
            std::unique_ptr<Derived> fixture_;
            std::exception_ptr setupException_;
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
} // namespace Canonique::Catch3

#if defined(CATCH_CONFIG_DISABLE)
#    define CATCH3_FIXTURE_TEST_CASE(ClassName, ...)                           \
        INTERNAL_CATCH_TESTCASE_METHOD_NO_REGISTRATION(                        \
            INTERNAL_CATCH_UNIQUE_NAME(CATCH3_INTERNAL_FIXTURE_TEST_),         \
            ClassName,                                                         \
            __VA_ARGS__)
#    define CATCH3_PERSISTENT_FIXTURE_TEST_CASE(ClassName, ...)                \
        INTERNAL_CATCH_TESTCASE_METHOD_NO_REGISTRATION(                        \
            INTERNAL_CATCH_UNIQUE_NAME(CATCH3_INTERNAL_PERSISTENT_TEST_),      \
            ClassName,                                                         \
            __VA_ARGS__)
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
                &::Canonique::Catch3::Detail::MakeLifecycleFixtureInvoker<     \
                    TestName>,                                                 \
                CATCH_INTERNAL_LINEINFO,                                       \
                #ClassName##_catch_sr,                                         \
                Catch::NameAndTags{ __VA_ARGS__ }); /* NOLINT */               \
        }                                                                      \
        CATCH_INTERNAL_STOP_WARNINGS_SUPPRESSION                               \
        void TestName::Catch3FixtureTestBody()

/// Registers a test case with a `LifecycleFixture` subclass: every run of it
/// has a fixture of its own and the whole lifecycle.
#    define CATCH3_FIXTURE_TEST_CASE(ClassName, ...)                           \
        CATCH3_INTERNAL_FIXTURE_TEST_CASE2(                                    \
            INTERNAL_CATCH_UNIQUE_NAME(CATCH3_INTERNAL_FIXTURE_TEST_),         \
            ClassName,                                                         \
            __VA_ARGS__)

#    define CATCH3_INTERNAL_PERSISTENT_FIXTURE_TEST_CASE2(TestName,            \
                                                          ClassName,           \
                                                          ...)                 \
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
                &::Canonique::Catch3::Detail::                                 \
                    MakePersistentLifecycleFixtureInvoker<TestName>,           \
                CATCH_INTERNAL_LINEINFO,                                       \
                #ClassName##_catch_sr,                                         \
                Catch::NameAndTags{ __VA_ARGS__ }); /* NOLINT */               \
        }                                                                      \
        CATCH_INTERNAL_STOP_WARNINGS_SUPPRESSION                               \
        void TestName::Catch3FixtureTestBody()

/// Registers a test case that keeps one `LifecycleFixture` for all its runs:
/// `SetUp` before the first, `BeforeEachRun` and `AfterEachRun` around each,
/// `TearDown` and the release of resources after the last.
#    define CATCH3_PERSISTENT_FIXTURE_TEST_CASE(ClassName, ...)                \
        CATCH3_INTERNAL_PERSISTENT_FIXTURE_TEST_CASE2(                         \
            INTERNAL_CATCH_UNIQUE_NAME(CATCH3_INTERNAL_PERSISTENT_TEST_),      \
            ClassName,                                                         \
            __VA_ARGS__)
#endif
