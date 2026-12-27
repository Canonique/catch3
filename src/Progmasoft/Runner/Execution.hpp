// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Results.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "Catalog.hpp"
#include "Json.hpp"
#include "Options.hpp"

namespace Catch
{
    struct ConfigData;
} // namespace Catch

namespace Progmasoft::Catch3::Runner
{
    /// The Catch2 configuration a process that runs tests uses for
    /// `options`.
    [[nodiscard]] Catch::ConfigData
    ToConfigData(const Options &options, const std::string &programName);

    /// Receives the events of the tests a `TestExecutor` runs, as the JSON
    /// messages a worker sends; see `Protocol.hpp`.
    using EventSink = std::function<void(const JsonValue &)>;

    /// Direct typed completion payload used in `--in-process` mode to avoid
    /// per-test JSON object construction and key lookups.
    struct TestEndEvent final
    {
        std::size_t index = 0;
        std::size_t attempt = 0;
        Outcome outcome = Outcome::kPassed;
        FailureCategory category = FailureCategory::kNone;
        std::size_t assertionsPassed = 0;
        std::size_t assertionsFailed = 0;
        std::int64_t durationMicroseconds = 0;
        std::string standardOutput;
        std::string standardError;
        std::string keptTemp;
    };

    using TestEndSink = std::function<void(TestEndEvent &&)>;

    /// Runs tests of this binary in this process with Catch2's engine: the
    /// sections, generators, assertions and listeners are Catch2's.
    ///
    /// One executor lives for the whole process, because Catch2 allows one
    /// run context per process; listeners see one test run, from the first
    /// test to the destruction of the executor.
    class TestExecutor final
    {
    public:
        TestExecutor(const Options &options,
                     const Catalog &catalog,
                     const std::string &programName,
                     EventSink sink,
                     TestEndSink endSink = {});
        TestExecutor(const TestExecutor &) = delete;
        TestExecutor &
        operator=(const TestExecutor &) = delete;
        ~TestExecutor();

        /// Runs one test. `temporaryDirectory` becomes TMPDIR, TMP and TEMP
        /// while it runs; empty leaves them alone. When `keepTempOnFailure`
        /// is true and a failing test writes files into `temporaryDirectory`,
        /// the populated directory is renamed to a preserved path reported in
        /// the `end` message and `temporaryDirectory` is recreated empty. When
        /// `recordSections` is false, section timing messages are omitted on
        /// the fast path and open sections are emitted only on crashes or slow
        /// progress updates.
        void
        Run(std::size_t index,
            std::size_t attempt,
            const std::string &temporaryDirectory,
            bool keepTempOnFailure = true,
            bool recordSections = false);

        /// The executor's Catch2 configuration and run context.
        struct State;

    private:
        std::unique_ptr<State> state_;
    };

    /// Serves a runner over the standard streams until it says to stop.
    [[nodiscard]] int
    RunWorker(const Options &options, const std::string &programName);

    /// Serves a runner inside a forked worker process using the already-loaded
    /// `catalog` from the coordinator without reloading or hashing it.
    [[nodiscard]] int
    RunForkedWorker(const Options &options,
                    const Catalog &catalog,
                    const std::string &programName);
} // namespace Progmasoft::Catch3::Runner
