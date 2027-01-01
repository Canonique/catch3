// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Progmasoft/Catch3/AssertionResult.hpp>
#include <Progmasoft/Catch3/Config.hpp>
#include <Progmasoft/Catch3/Interfaces/EventListenerFactory.hpp>
#include <Progmasoft/Catch3/Interfaces/IEventListener.hpp>
#include <Progmasoft/Catch3/Interfaces/IRegistryHub.hpp>
#include <Progmasoft/Catch3/Internal/AssertionHandler.hpp>
#include <Progmasoft/Catch3/Internal/Context.hpp>
#include <Progmasoft/Catch3/Internal/ReporterRegistry.hpp>
#include <Progmasoft/Catch3/Internal/RunContext.hpp>
#include <Progmasoft/Catch3/Internal/StdStreams.hpp>
#include <Progmasoft/Catch3/Internal/StringManip.hpp>
#include <Progmasoft/Catch3/Reporters/Multi.hpp>
#include <Progmasoft/Catch3/TestCaseInfo.hpp>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <optional>
#include <sstream>
#include <system_error>
#include <utility>

#if !defined(_WIN32)
#    include <csignal>
#    include <unistd.h>
#endif

#include "Execution.hpp"
#include "Process.hpp"
#include "Protocol.hpp"
#include "ResultsJson.hpp"
#include "TemporaryDirectory.hpp"

namespace Progmasoft::Catch3::Runner
{
    namespace
    {
        using Clock = std::chrono::steady_clock;

        std::int64_t
        MicrosecondsBetween(Clock::time_point start, Clock::time_point end)
        {
            return std::chrono::duration_cast<std::chrono::microseconds>(
                       end - start)
                .count();
        }

        FailureCategory
        CategoryOf(Catch::ResultWas::OfType type)
        {
            switch (type)
            {
                case Catch::ResultWas::ExpressionFailed:
                    return FailureCategory::kAssertion;
                case Catch::ResultWas::ExplicitFailure:
                    return FailureCategory::kExplicitFailure;
                case Catch::ResultWas::ThrewException:
                case Catch::ResultWas::Exception:
                    return FailureCategory::kUnexpectedException;
                case Catch::ResultWas::DidntThrowException:
                    return FailureCategory::kMissingException;
                case Catch::ResultWas::FatalErrorCondition:
                    return FailureCategory::kCrash;
                default:
                    return FailureCategory::kNone;
            }
        }

        std::string
        Location(const Catch::SourceLineInfo &info)
        {
            return std::string{ info.file } + ":" + std::to_string(info.line);
        }

#if !defined(_WIN32)
        constexpr std::size_t kSignalMaxSections = 8;
        constexpr std::size_t kSignalSectionNameSize = 128;

        volatile sig_atomic_t g_signalEventFd = -1;
        volatile sig_atomic_t g_signalSectionCount = 0;
        char g_signalSectionNames[kSignalMaxSections][kSignalSectionNameSize]{};

        void
        SignalAppendLiteral(char *buf,
                            std::size_t &pos,
                            std::size_t cap,
                            const char *text) noexcept
        {
            if (text == nullptr)
            {
                return;
            }
            while (*text != '\0' && pos < cap)
            {
                buf[pos++] = *text++;
            }
        }

        void
        SignalAppendJsonEscaped(char *buf,
                                std::size_t &pos,
                                std::size_t cap,
                                const char *text) noexcept
        {
            if (text == nullptr)
            {
                return;
            }
            while (*text != '\0' && pos + 2 < cap)
            {
                const unsigned char ch = static_cast<unsigned char>(*text++);
                if (ch == '"' || ch == '\\')
                {
                    buf[pos++] = '\\';
                    buf[pos++] = static_cast<char>(ch);
                }
                else if (ch >= 0x20U)
                {
                    buf[pos++] = static_cast<char>(ch);
                }
            }
        }

        void
        SignalAppendUnsigned(char *buf,
                             std::size_t &pos,
                             std::size_t cap,
                             std::size_t value) noexcept
        {
            char digits[32];
            std::size_t count = 0;
            do
            {
                digits[count++] = static_cast<char>('0' + (value % 10U));
                value /= 10U;
            } while (value > 0U && count < sizeof(digits));
            while (count > 0U && pos < cap)
            {
                buf[pos++] = digits[--count];
            }
        }

        void
        HandleHangProbeSignal(int) noexcept
        {
            const int fd = static_cast<int>(g_signalEventFd);
            if (fd < 0)
            {
                return;
            }
            char buf[2048];
            std::size_t pos = 0;
            const std::size_t cap = sizeof(buf) - 1;
            const auto sections = static_cast<std::size_t>(
                g_signalSectionCount > 0 ? g_signalSectionCount : 0);
            const std::size_t limit
                = sections < kSignalMaxSections ? sections : kSignalMaxSections;
            for (std::size_t depth = 0; depth < limit; ++depth)
            {
                SignalAppendLiteral(buf,
                                    pos,
                                    cap,
                                    R"({"t":"section","begin":true,"name":")");
                SignalAppendJsonEscaped(buf,
                                        pos,
                                        cap,
                                        g_signalSectionNames[depth]);
                SignalAppendLiteral(buf, pos, cap, R"(","depth":)");
                SignalAppendUnsigned(buf, pos, cap, depth);
                SignalAppendLiteral(buf,
                                    pos,
                                    cap,
                                    R"(,"at":0})"
                                    "\n");
            }
#    if !defined(CATCH_CONFIG_THREAD_SAFE_ASSERTIONS)
            const auto &info
                = Catch::Detail::g_fastAssertionState.lastKnownLineInfo;
            if (info.file != nullptr
                && info.line != static_cast<std::size_t>(-1))
            {
                SignalAppendLiteral(buf, pos, cap, R"({"t":"at","location":")");
                SignalAppendJsonEscaped(buf, pos, cap, info.file);
                SignalAppendLiteral(buf, pos, cap, ":");
                SignalAppendUnsigned(buf, pos, cap, info.line);
                SignalAppendLiteral(buf,
                                    pos,
                                    cap,
                                    R"("})"
                                    "\n");
            }
#    endif
            if (pos > 0)
            {
                const ssize_t ignored = ::write(fd, buf, pos);
                static_cast<void>(ignored);
            }
        }
#endif

        /// Turns the events of Catch2's engine into protocol messages.
        class ProtocolListener final: public Catch::IEventListener
        {
        public:
            ProtocolListener(const Catch::IConfig *config,
                             EventSink sink,
                             TestEndSink endSink,
                             bool includeSuccessful,
                             bool trackAssertionStarts,
                             bool skipRootSection)
                : IEventListener{ config }
                , sink_{ std::move(sink) }
                , endSink_{ std::move(endSink) }
                , includeSuccessful_{ includeSuccessful }
                , skipRootSection_{ skipRootSection }
            {
                // Captured output belongs to the test that printed it.
                m_preferences.shouldRedirectStdOut = true;
                m_preferences.shouldReportAllAssertions = includeSuccessful;
                m_preferences.shouldReportAllAssertionStarts
                    = trackAssertionStarts;
            }

            void
            Begin(std::size_t index,
                  std::size_t attempt,
                  const std::string &tempDir,
                  TemporaryDirectoryScope *tempScope,
                  bool keepTempOnFailure,
                  bool recordSections)
            {
                index_ = index;
                attempt_ = attempt;
                tempDir_ = tempDir;
                tempScope_ = tempScope;
                keepTempOnFailure_ = keepTempOnFailure;
                recordSections_ = recordSections;
                tempDirNeedsReset_ = false;
                depth_ = skipRootSection_ ? 1 : 0;
                sections_.clear();
                sectionStarts_.clear();
                openSectionLines_.clear();
                flushedSectionCount_ = 0;
#if !defined(_WIN32)
                g_signalSectionCount = 0;
#endif
                firstCategory_ = FailureCategory::kNone;
                lastLineInfo_ = Catch::SourceLineInfo{ nullptr, 0 };
                assertionStarts_ = 0;
                lastSentLocation_ = Clock::time_point{};
            }

            void
            noMatchingTestCases(Catch::StringRef) override
            {}

            void
            reportInvalidTestSpec(Catch::StringRef) override
            {}

            void
            testRunStarting(const Catch::TestRunInfo &) override
            {}

            void
            testCaseStarting(const Catch::TestCaseInfo &) override
            {
                start_ = Clock::now();
            }

            void
            testCasePartialStarting(const Catch::TestCaseInfo &,
                                    std::uint64_t) override
            {
                // Every run through the test case enters the sections
                // again; depth starts over.
                depth_ = skipRootSection_ ? 1 : 0;
                sections_.clear();
                sectionStarts_.clear();
                openSectionLines_.clear();
                flushedSectionCount_ = 0;
#if !defined(_WIN32)
                g_signalSectionCount = 0;
#endif
            }

            void
            sectionStarting(const Catch::SectionInfo &info) override
            {
                // Catch2 reports the test case itself as the outermost
                // section; the runner counts real sections only.
                if (depth_++ == 0)
                {
                    return;
                }
                const std::size_t depthIndex = sections_.size();
                sections_.push_back(info.name);
#if !defined(_WIN32)
                if (g_signalEventFd >= 0 && depthIndex < kSignalMaxSections)
                {
                    const std::size_t copyLen
                        = std::min<std::size_t>(info.name.size(),
                                                kSignalSectionNameSize - 1);
                    std::memcpy(g_signalSectionNames[depthIndex],
                                info.name.data(),
                                copyLen);
                    g_signalSectionNames[depthIndex][copyLen] = '\0';
                    g_signalSectionCount
                        = static_cast<sig_atomic_t>(depthIndex + 1);
                }
#endif
                if (recordSections_)
                {
                    const auto now = Clock::now();
                    sectionStarts_.push_back(now);
                    JsonValue message = Message("section");
                    message.Set("begin", true);
                    message.Set("name", info.name);
                    message.Set("file", std::string{ info.lineInfo.file });
                    message.Set("line", info.lineInfo.line);
                    message.Set("depth", depthIndex);
                    message.Set("at", MicrosecondsBetween(start_, now));
                    sink_(message);
                    flushedSectionCount_ = sections_.size();
                }
                else
                {
                    openSectionLines_.push_back(info.lineInfo);
                }
            }

            void
            sectionEnded(const Catch::SectionStats &stats) override
            {
                if (stats.missingAssertions)
                {
                    // --warn=no-assertions: say why the test failed.
                    AssertionRecord record;
                    record.file
                        = std::string{ stats.sectionInfo.lineInfo.file };
                    record.line = stats.sectionInfo.lineInfo.line;
                    record.message = "no assertion ran in "
                                     + stats.sectionInfo.name
                                     + " (--warn=no-assertions)";
                    record.sections = sections_;
                    record.category = FailureCategory::kAssertion;
                    if (firstCategory_ == FailureCategory::kNone)
                    {
                        firstCategory_ = record.category;
                    }
                    JsonValue message = ToJson(record);
                    message.Set("t", "assertion");
                    sink_(message);
                }
                if (depth_ == 0)
                {
                    return;
                }
                if (--depth_ == 0 || sections_.empty())
                {
                    return;
                }
                const std::size_t depthIndex = sections_.size() - 1;
                if (recordSections_ || depthIndex < flushedSectionCount_)
                {
                    const auto now = Clock::now();
                    JsonValue message = Message("section");
                    message.Set("begin", false);
                    message.Set("depth", depthIndex);
                    message.Set("at", MicrosecondsBetween(start_, now));
                    const auto startedAt = depthIndex < sectionStarts_.size()
                                               ? sectionStarts_[depthIndex]
                                               : start_;
                    message.Set("duration",
                                MicrosecondsBetween(startedAt, now));
                    sink_(message);
                    flushedSectionCount_
                        = std::min(flushedSectionCount_, depthIndex);
                }
                sections_.pop_back();
#if !defined(_WIN32)
                if (g_signalEventFd >= 0)
                {
                    g_signalSectionCount
                        = static_cast<sig_atomic_t>(sections_.size());
                }
#endif
                if (!sectionStarts_.empty())
                {
                    sectionStarts_.pop_back();
                }
                if (!openSectionLines_.empty())
                {
                    openSectionLines_.pop_back();
                }
            }

            void
            assertionStarting(const Catch::AssertionInfo &info) override
            {
                lastLineInfo_ = info.lineInfo;
                // A hang is only noticed from outside: report the first
                // assertion so a hang right after it has a location, then poll
                // sparsely and emit again only every 200 ms.
                const std::uint64_t count = assertionStarts_++;
                if (count < 8U || (count & 255U) == 0U)
                {
                    const auto now = Clock::now();
                    const bool first = lastSentLocation_ == Clock::time_point{};
                    if (first
                        || now - lastSentLocation_
                               > std::chrono::milliseconds(200))
                    {
                        lastSentLocation_ = now;
                        FlushOpenSections(now);
                        JsonValue message = Message("at");
                        message.Set("location", Location(lastLineInfo_));
                        sink_(message);
                    }
                }
            }

            void
            assertionEnded(const Catch::AssertionStats &stats) override
            {
                const auto &result = stats.assertionResult;
                const bool skipped
                    = result.getResultType() == Catch::ResultWas::ExplicitSkip;
                const bool passed = result.succeeded() || skipped;
                if (passed && !includeSuccessful_ && !skipped)
                {
                    return;
                }
                AssertionRecord record;
                record.file = std::string{ result.getSourceInfo().file };
                record.line = result.getSourceInfo().line;
                record.macro = std::string{ result.getTestMacroName() };
                if (result.hasExpression())
                {
                    record.expression = result.getExpression();
                    record.expansion = result.getExpandedExpression();
                }
                record.message = std::string{ result.getMessage() };
                for (const auto &info : stats.infoMessages)
                {
                    if (info.type == Catch::ResultWas::Info
                        || info.type == Catch::ResultWas::Warning)
                    {
                        record.context.push_back(info.message);
                    }
                }
                record.sections = sections_;
                record.passed = passed;
                record.category = skipped ? FailureCategory::kNone
                                          : CategoryOf(result.getResultType());
                record.allowed = !passed && result.isOk();
                if (!passed && !record.allowed
                    && firstCategory_ == FailureCategory::kNone)
                {
                    firstCategory_ = record.category;
                }
                JsonValue message = ToJson(record);
                message.Set("t", "assertion");
                sink_(message);
            }

            void
            benchmarkPreparing(Catch::StringRef) override
            {}

            void
            benchmarkStarting(const Catch::BenchmarkInfo &) override
            {}

            void
            benchmarkEnded(const Catch::BenchmarkStats<> &stats) override
            {
                BenchmarkRecord record;
                record.name = stats.info.name;
                record.samples = stats.samples.size();
                record.iterations
                    = static_cast<std::size_t>(stats.info.iterations);
                record.meanNanoseconds = stats.mean.point.count();
                record.lowMeanNanoseconds = stats.mean.lower_bound.count();
                record.highMeanNanoseconds = stats.mean.upper_bound.count();
                record.standardDeviationNanoseconds
                    = stats.standardDeviation.point.count();
                record.outlierVariance = stats.outlierVariance;
                JsonValue message = ToJson(record);
                message.Set("t", "benchmark");
                sink_(message);
            }

            void
            benchmarkFailed(Catch::StringRef) override
            {}

            void
            testCasePartialEnded(const Catch::TestCaseStats &,
                                 std::uint64_t) override
            {}

            void
            testCaseEnded(const Catch::TestCaseStats &stats) override
            {
                const auto &counts = stats.totals.testCases;
                Outcome outcome = Outcome::kPassed;
                if (counts.failed > 0)
                {
                    outcome = Outcome::kFailed;
                }
                else if (counts.failedButOk > 0)
                {
                    outcome = Outcome::kFailedAsExpected;
                }
                else if (counts.skipped > 0)
                {
                    outcome = Outcome::kSkipped;
                }
                FailureCategory category = firstCategory_;
                if (outcome == Outcome::kFailed
                    && category == FailureCategory::kNone)
                {
                    // A [!shouldfail] test that passed, or a test without
                    // assertions under --warn=no-assertions.
                    category = FailureCategory::kAssertion;
                }
                std::string keptTemp;
                if (!tempDir_.empty()
                    && (tempScope_ == nullptr
                        || !tempScope_->IsUntouchedEmpty(tempDir_)))
                {
                    if (!IsRealDirectory(tempDir_))
                    {
                        tempDirNeedsReset_ = true;
                    }
                    else if (!IsDirectoryEmpty(tempDir_))
                    {
                        if (keepTempOnFailure_ && IsFailure(outcome))
                        {
                            const std::string preserved
                                = tempDir_ + "-keep-" + std::to_string(index_)
                                  + "-" + std::to_string(attempt_) + "-"
                                  + std::to_string(++keptCounter_);
                            std::error_code error;
                            std::filesystem::rename(tempDir_, preserved, error);
                            if (!error)
                            {
                                keptTemp = preserved;
                                std::error_code recreateError;
                                std::filesystem::create_directories(
                                    tempDir_,
                                    recreateError);
                                if (recreateError || !IsRealDirectory(tempDir_))
                                {
                                    tempDirNeedsReset_ = true;
                                }
                                else if (tempScope_ != nullptr)
                                {
                                    tempScope_->Restamp(tempDir_);
                                }
                            }
                            else
                            {
                                tempDirNeedsReset_ = true;
                            }
                        }
                        else if (!ClearDirectoryContents(tempDir_))
                        {
                            tempDirNeedsReset_ = true;
                        }
                        else if (tempScope_ != nullptr)
                        {
                            tempScope_->Restamp(tempDir_);
                        }
                    }
                    else if (tempScope_ != nullptr)
                    {
                        tempScope_->Restamp(tempDir_);
                    }
                }
                const std::int64_t duration
                    = MicrosecondsBetween(start_, Clock::now());
                const std::size_t failedAssertions
                    = stats.totals.assertions.failed
                      + stats.totals.assertions.failedButOk;
                if (endSink_)
                {
                    TestEndEvent event;
                    event.index = index_;
                    event.attempt = attempt_;
                    event.outcome = outcome;
                    event.category = outcome == Outcome::kFailed
                                         ? category
                                         : FailureCategory::kNone;
                    event.assertionsPassed = stats.totals.assertions.passed;
                    event.assertionsFailed = failedAssertions;
                    event.durationMicroseconds = duration;
                    event.standardOutput = stats.stdOut;
                    event.standardError = stats.stdErr;
                    event.keptTemp = std::move(keptTemp);
                    endSink_(std::move(event));
                    return;
                }
                JsonValue message = Message("end");
                message.Set("index", index_);
                message.Set("attempt", attempt_);
                message.Set("outcome", OutcomeName(outcome));
                if (outcome == Outcome::kFailed)
                {
                    message.Set("category", CategoryName(category));
                }
                message.Set("passed", stats.totals.assertions.passed);
                // Failures [!mayfail] and [!shouldfail] allow are failures
                // too; the verdict says whether they count.
                message.Set("failed", failedAssertions);
                message.Set("duration", duration);
                if (!stats.stdOut.empty())
                {
                    message.Set("stdout", stats.stdOut);
                }
                if (!stats.stdErr.empty())
                {
                    message.Set("stderr", stats.stdErr);
                }
                if (!keptTemp.empty())
                {
                    message.Set("keptTemp", keptTemp);
                }
                sink_(message);
            }

            [[nodiscard]] bool
            NeedsTempDirReset() const noexcept
            {
                return tempDirNeedsReset_;
            }

            void
            testRunEnded(const Catch::TestRunStats &) override
            {}

            void
            fatalErrorEncountered(Catch::StringRef error) override
            {
                FlushOpenSections(Clock::now());
                Catch::SourceLineInfo location = lastLineInfo_;
#if !defined(CATCH_CONFIG_THREAD_SAFE_ASSERTIONS)
                if (location.file == nullptr
                    && Catch::Detail::g_fastAssertionState.lastKnownLineInfo
                               .file
                           != nullptr
                    && Catch::Detail::g_fastAssertionState.lastKnownLineInfo
                               .line
                           != static_cast<std::size_t>(-1))
                {
                    location
                        = Catch::Detail::g_fastAssertionState.lastKnownLineInfo;
                }
#endif
                JsonValue message = Message("fatal");
                message.Set("message", std::string{ error });
                message.Set("location",
                            location.file != nullptr ? Location(location)
                                                     : std::string{});
                sink_(message);
            }

        private:
            void
            FlushOpenSections(Clock::time_point now)
            {
                if (recordSections_ || flushedSectionCount_ >= sections_.size())
                {
                    return;
                }
                for (std::size_t depth = flushedSectionCount_;
                     depth < sections_.size();
                     ++depth)
                {
                    JsonValue message = Message("section");
                    message.Set("begin", true);
                    message.Set("name", sections_[depth]);
                    if (depth < openSectionLines_.size()
                        && openSectionLines_[depth].file != nullptr)
                    {
                        message.Set(
                            "file",
                            std::string{ openSectionLines_[depth].file });
                        message.Set("line", openSectionLines_[depth].line);
                    }
                    message.Set("depth", depth);
                    message.Set("at", MicrosecondsBetween(start_, now));
                    sink_(message);
                }
                flushedSectionCount_ = sections_.size();
            }

            EventSink sink_;
            TestEndSink endSink_;
            bool includeSuccessful_;
            bool skipRootSection_ = false;
            std::size_t index_ = 0;
            std::size_t attempt_ = 0;
            std::string tempDir_;
            TemporaryDirectoryScope *tempScope_ = nullptr;
            bool keepTempOnFailure_ = true;
            bool recordSections_ = false;
            bool tempDirNeedsReset_ = false;
            std::size_t keptCounter_ = 0;
            std::size_t depth_ = 0;
            std::vector<std::string> sections_;
            std::vector<Clock::time_point> sectionStarts_;
            std::vector<Catch::SourceLineInfo> openSectionLines_;
            std::size_t flushedSectionCount_ = 0;
            Clock::time_point start_;
            FailureCategory firstCategory_ = FailureCategory::kNone;
            Catch::SourceLineInfo lastLineInfo_{ nullptr, 0 };
            std::uint64_t assertionStarts_ = 0;
            Clock::time_point lastSentLocation_;
        };
    } // namespace

    Catch::ConfigData
    ToConfigData(const Options &options, const std::string &programName)
    {
        Catch::ConfigData data;
        data.showSuccessfulTests = options.includeSuccessful;
        data.shouldDebugBreak = options.breakIntoDebugger;
        data.noThrow = options.noThrow;
        data.filenamesAsTags = options.filenamesAsTags;
        data.allowZeroTests = options.allowNoTests;
        data.rngSeed = options.seed;
        data.rngSeedWasFixed = true;
        data.skipBenchmarks = options.skipBenchmarks;
        data.benchmarkNoAnalysis = options.benchmarkNoAnalysis;
        data.benchmarkSamples = options.benchmarkSamples;
        data.benchmarkResamples = options.benchmarkResamples;
        data.benchmarkConfidenceInterval = options.benchmarkConfidenceInterval;
        data.benchmarkWarmupTime = options.benchmarkWarmupTime.count();
        unsigned int warnings = Catch::WarnAbout::Nothing;
        if (options.warnNoAssertions)
        {
            warnings |= Catch::WarnAbout::NoAssertions;
        }
        if (options.warnUnmatchedSpecs)
        {
            warnings |= Catch::WarnAbout::UnmatchedTestSpec;
        }
        if (options.warnInfiniteGenerators)
        {
            warnings |= Catch::WarnAbout::InfiniteGenerator;
        }
        data.warnings = static_cast<Catch::WarnAbout::What>(warnings);
        data.runOrder = Catch::TestRunOrder::Declared;
        data.processName = programName;
        data.testsOrTags = options.testSpecs;
        for (const auto &section : options.sections)
        {
            data.pathFilters.emplace_back(Catch::PathFilter::For::Section,
                                          Catch::trim(section));
        }
        for (const auto &path : options.paths)
        {
            data.useNewPathFilteringBehaviour = true;
            data.pathFilters.emplace_back(
                path[0] == 'c' ? Catch::PathFilter::For::Section
                               : Catch::PathFilter::For::Generator,
                Catch::trim(path.substr(2)));
        }
        return data;
    }

    namespace
    {
        /// The executor whose test is running, for the exit handler.
        std::atomic<TestExecutor::State *> runningState{ nullptr };

        /// A test that calls `exit` never ends, and what Catch captured of
        /// its output would be lost with the process: it is written where
        /// the runner reads the process's own output.
        void
        WriteCapturedOutputAtExit();
    } // namespace

    struct TestExecutor::State final
    {
        Catch::Config config;
        const Catalog &catalog;
        ProtocolListener *listener = nullptr;
        std::optional<Catch::RunContext> context;
        std::string requestedTempDir;
        std::string activeTempDir;
        std::size_t tempResetCounter = 0;
        std::optional<TemporaryDirectoryScope> tempScope;
        std::optional<Canonique::Catch3::Runner::BenchConnection> benchmarks;

        State(const Catch::ConfigData &data, const Catalog &knownTests)
            : config{ data }
            , catalog{ knownTests }
        {}
    };

    TestExecutor::TestExecutor(const Options &options,
                               const Catalog &catalog,
                               const std::string &programName,
                               EventSink sink,
                               TestEndSink endSink)
        : state_{ std::make_unique<State>(ToConfigData(options, programName),
                                          catalog) }
    {
        Catch::getCurrentMutableContext().setConfig(&state_->config);
        state_->benchmarks.emplace(options, sink);
        const auto &listeners
            = Catch::getRegistryHub().getReporterRegistry().getListeners();
#if !defined(_WIN32) && !defined(CATCH_CONFIG_THREAD_SAFE_ASSERTIONS)
        // On POSIX, hang diagnostics are delivered on demand via SIGUSR1 so
        // both in-process runs and workers use the zero-overhead inline
        // assertion fast path.
        const bool trackAssertionStarts = false;
#else
        const bool trackAssertionStarts = !options.inProcess;
#endif
        const bool skipRootSection
            = listeners.empty() && !options.warnNoAssertions;
        auto listener
            = std::make_unique<ProtocolListener>(&state_->config,
                                                 std::move(sink),
                                                 std::move(endSink),
                                                 options.includeSuccessful,
                                                 trackAssertionStarts,
                                                 skipRootSection);
        state_->listener = listener.get();
        Catch::IEventListenerPtr reporter;
        if (listeners.empty())
        {
            reporter = std::move(listener);
        }
        else
        {
            auto multi
                = std::make_unique<Catch::MultiReporter>(&state_->config);
            for (const auto &factory : listeners)
            {
                multi->addListener(factory->create(&state_->config));
            }
            multi->addReporter(std::move(listener));
            reporter = std::move(multi);
        }
        Catch::seedRng(state_->config);
        state_->context.emplace(&state_->config, std::move(reporter));
        if (skipRootSection)
        {
            state_->context->setSkipRootSectionEvents(true);
        }
        state_->context->engageFatalConditionHandler();
        static const bool registered
            = std::atexit(&WriteCapturedOutputAtExit) == 0;
        static_cast<void>(registered);
    }

    TestExecutor::~TestExecutor()
    {
        if (state_->context)
        {
            state_->context->disengageFatalConditionHandler();
        }
        // The run context reports the end of the run to the listeners.
        state_->context.reset();
        state_->tempScope.reset();
        if (!state_->activeTempDir.empty()
            && state_->activeTempDir != state_->requestedTempDir
            && IsRealDirectory(state_->activeTempDir)
            && IsDirectoryEmpty(state_->activeTempDir))
        {
            std::error_code error;
            std::filesystem::remove(state_->activeTempDir, error);
        }
        Catch::getCurrentMutableContext().setConfig(nullptr);
    }

    void
    TestExecutor::Run(std::size_t index,
                      std::size_t attempt,
                      const std::string &temporaryDirectory,
                      bool keepTempOnFailure,
                      bool recordSections)
    {
        if (index >= state_->catalog.Handles().size())
        {
            return;
        }
        if (temporaryDirectory.empty())
        {
            state_->tempScope.reset();
            state_->requestedTempDir.clear();
            state_->activeTempDir.clear();
        }
        else
        {
            const bool requestedChanged
                = temporaryDirectory != state_->requestedTempDir;
            const bool listenerReset = state_->listener->NeedsTempDirReset();
            bool needReset
                = requestedChanged || listenerReset || !state_->tempScope;
            if (!needReset)
            {
#if defined(_WIN32)
                if (!state_->tempScope->EnsureActive(state_->activeTempDir))
                {
                    needReset = true;
                }
#else
                if (state_->tempScope->IsUntouchedEmpty(state_->activeTempDir))
                {
                    state_->tempScope->EnsureEnvironment(state_->activeTempDir);
                }
                else if (!state_->tempScope->EnsureActive(
                             state_->activeTempDir))
                {
                    needReset = true;
                }
#endif
            }
            if (needReset)
            {
                state_->tempScope.reset();
                state_->requestedTempDir = temporaryDirectory;
                state_->activeTempDir
                    = (requestedChanged && !listenerReset)
                          ? temporaryDirectory
                          : temporaryDirectory + "-r"
                                + std::to_string(++state_->tempResetCounter);
                state_->tempScope.emplace(state_->activeTempDir);
            }
        }
        state_->listener->Begin(index,
                                attempt,
                                state_->activeTempDir,
                                state_->tempScope ? &*state_->tempScope
                                                  : nullptr,
                                keepTempOnFailure,
                                recordSections);
        runningState.store(state_.get());
        static_cast<void>(
            state_->context->runTest(state_->catalog.Handles()[index]));
        runningState.store(nullptr);
    }

    namespace
    {
        void
        WriteCapturedOutputAtExit()
        {
            TestExecutor::State *state = runningState.exchange(nullptr);
            if (state == nullptr || !state->context)
            {
                return;
            }
            const std::string output = state->context->endCapture();
            std::fflush(stdout);
            std::fflush(stderr);
            WriteStandardError(output);
        }

        bool
        ConsumeLiteral(std::string_view &input,
                       std::string_view prefix) noexcept
        {
            if (input.size() < prefix.size()
                || input.substr(0, prefix.size()) != prefix)
            {
                return false;
            }
            input.remove_prefix(prefix.size());
            return true;
        }

        bool
        ConsumeUnsigned(std::string_view &input, std::size_t &out) noexcept
        {
            const char *begin = input.data();
            const char *end = begin + input.size();
            const auto [ptr, ec] = std::from_chars(begin, end, out);
            if (ec != std::errc{} || ptr == begin)
            {
                return false;
            }
            input.remove_prefix(static_cast<std::size_t>(ptr - begin));
            return true;
        }

        bool
        ParseFastRunCommand(std::string_view line,
                            std::size_t &index,
                            std::size_t &attempt,
                            std::string &tempDir,
                            bool &keepTemp,
                            bool &recordSections)
        {
            if (!ConsumeLiteral(line, R"({"t":"run","index":)")
                || !ConsumeUnsigned(line, index)
                || !ConsumeLiteral(line, R"(,"attempt":)")
                || !ConsumeUnsigned(line, attempt)
                || !ConsumeLiteral(line, R"(,"temp":")"))
            {
                return false;
            }
            const std::size_t closeQuote = line.find('"');
            if (closeQuote == std::string_view::npos)
            {
                return false;
            }
            const std::string_view rawTemp = line.substr(0, closeQuote);
            if (rawTemp.find('\\') != std::string_view::npos)
            {
                return false;
            }
            line.remove_prefix(closeQuote + 1);
            keepTemp = true;
            recordSections = false;
            if (ConsumeLiteral(line, R"(,"keepTemp":false)"))
            {
                keepTemp = false;
            }
            if (ConsumeLiteral(line, R"(,"sections":true)"))
            {
                recordSections = true;
            }
            if (line != "}")
            {
                return false;
            }
            tempDir.assign(rawTemp);
            return true;
        }

        template<typename Int>
        bool
        AppendInt(char *&ptr, char *end, Int value) noexcept
        {
            const auto [next, ec] = std::to_chars(ptr, end, value);
            if (ec != std::errc{})
            {
                return false;
            }
            ptr = next;
            return true;
        }

        bool
        AppendText(char *&ptr, const char *end, std::string_view text) noexcept
        {
            if (static_cast<std::size_t>(end - ptr) < text.size())
            {
                return false;
            }
            std::memcpy(ptr, text.data(), text.size());
            ptr += text.size();
            return true;
        }

        int
        RunWorkerLoop(const Options &options,
                      const Catalog &catalog,
                      const std::string &programName,
                      bool sendCatalogIdentity)
        {
            QuietCrashReporting();
            auto streams = TakeStandardStreams();
            if (!streams)
            {
                std::fprintf(stderr,
                             "catch3 worker: %s\n",
                             streams.GetError().Message().c_str());
                return 1;
            }
#if !defined(_WIN32)
            g_signalEventFd
                = static_cast<sig_atomic_t>(streams->events.NativeHandle());
            g_signalSectionCount = 0;
            struct sigaction probeAction{};
            probeAction.sa_handler = &HandleHangProbeSignal;
            sigemptyset(&probeAction.sa_mask);
            probeAction.sa_flags = SA_RESTART;
            sigaction(SIGUSR1, &probeAction, nullptr);
#endif
            MessageWriter writer{ streams->events };
            bool connected = true;
            const auto send = [&](const JsonValue &message) {
                if (connected && !writer.Send(message))
                {
                    // The runner is gone; there is no one to report to.
                    connected = false;
                }
            };
            const auto sendEnd = [&](TestEndEvent &&event) {
                if (!connected)
                {
                    return;
                }
                if (event.outcome == Outcome::kPassed
                    && event.standardOutput.empty()
                    && event.standardError.empty() && event.keptTemp.empty())
                {
                    char buf[256];
                    char *ptr = buf;
                    char *const end = std::end(buf);
                    if (AppendText(ptr, end, R"({"t":"end","index":)")
                        && AppendInt(ptr, end, event.index)
                        && AppendText(ptr, end, R"(,"attempt":)")
                        && AppendInt(ptr, end, event.attempt)
                        && AppendText(ptr,
                                      end,
                                      R"(,"outcome":"passed","passed":)")
                        && AppendInt(ptr, end, event.assertionsPassed)
                        && AppendText(ptr, end, R"(,"failed":)")
                        && AppendInt(ptr, end, event.assertionsFailed)
                        && AppendText(ptr, end, R"(,"duration":)")
                        && AppendInt(ptr, end, event.durationMicroseconds)
                        && AppendText(ptr, end, "}\n"))
                    {
                        if (!streams->events.Write(std::string_view{
                                buf,
                                static_cast<std::size_t>(ptr - buf) }))
                        {
                            connected = false;
                        }
                        return;
                    }
                }
                JsonValue message = Message("end");
                message.Set("index", event.index);
                message.Set("attempt", event.attempt);
                message.Set("outcome", OutcomeName(event.outcome));
                if (event.outcome == Outcome::kFailed)
                {
                    message.Set("category", CategoryName(event.category));
                }
                message.Set("passed", event.assertionsPassed);
                message.Set("failed", event.assertionsFailed);
                message.Set("duration", event.durationMicroseconds);
                if (!event.standardOutput.empty())
                {
                    message.Set("stdout", event.standardOutput);
                }
                if (!event.standardError.empty())
                {
                    message.Set("stderr", event.standardError);
                }
                if (!event.keptTemp.empty())
                {
                    message.Set("keptTemp", event.keptTemp);
                }
                send(message);
            };
            // Listeners are created, and told of the run, before the greeting.
            // What they print then travels in the greeting: through the error
            // stream it could arrive after the runner gave this worker a test,
            // and pass for that test's output.
            std::ostringstream startup;
            auto *const previousOut = Catch::cout().rdbuf(startup.rdbuf());
            auto *const previousErr = Catch::cerr().rdbuf(startup.rdbuf());
            auto *const previousLog = Catch::clog().rdbuf(startup.rdbuf());
            TestExecutor executor{ options,
                                   catalog,
                                   programName,
                                   send,
                                   sendEnd };
            Catch::cout().rdbuf(previousOut);
            Catch::cerr().rdbuf(previousErr);
            Catch::clog().rdbuf(previousLog);
            std::fflush(stdout);
            std::fflush(stderr);

            JsonValue hello = Message("hello");
            hello.Set("output", startup.str());
            hello.Set("pid", CurrentProcessId());
            if (sendCatalogIdentity)
            {
                hello.Set("identity", catalog.Identity());
            }
            else
            {
                hello.Set("identity", "forked");
            }
            hello.Set("tests", catalog.Tests().size());
            hello.Set("protocol", kWorkerProtocolVersion);
            send(hello);
            LineReader commands{ streams->commands };
            std::string fastTempDir;
            while (connected)
            {
                const auto line = commands.Next();
                if (!line)
                {
                    break;
                }
                std::size_t fastIndex = 0;
                std::size_t fastAttempt = 0;
                bool fastKeepTemp = true;
                bool fastRecordSections = false;
                if (ParseFastRunCommand(*line,
                                        fastIndex,
                                        fastAttempt,
                                        fastTempDir,
                                        fastKeepTemp,
                                        fastRecordSections))
                {
                    executor.Run(fastIndex,
                                 fastAttempt,
                                 fastTempDir,
                                 fastKeepTemp,
                                 fastRecordSections);
                    continue;
                }
                if (*line == R"({"t":"quit"})")
                {
                    break;
                }
                const auto command = ParseJson(*line);
                if (!command)
                {
                    continue;
                }
                const std::string &kind = (*command)["t"].AsString();
                if (kind == "quit")
                {
                    break;
                }
                if (kind == "run")
                {
                    const bool keepTemp
                        = (*command)["keepTemp"].AsBoolean(true);
                    const bool recordSections
                        = (*command)["sections"].AsBoolean(false);
                    executor.Run(static_cast<std::size_t>(
                                     (*command)["index"].AsUnsigned()),
                                 static_cast<std::size_t>(
                                     (*command)["attempt"].AsUnsigned()),
                                 (*command)["temp"].AsString(),
                                 keepTemp,
                                 recordSections);
                }
            }
#if !defined(_WIN32)
            g_signalEventFd = -1;
            g_signalSectionCount = 0;
#endif
            return 0;
        }
    } // namespace

    int
    RunWorker(const Options &options, const std::string &programName)
    {
        auto catalog = Catalog::Load();
        if (!catalog)
        {
            std::fprintf(stderr,
                         "catch3 worker: %s\n",
                         catalog.GetError().Message().c_str());
            return 1;
        }
        return RunWorkerLoop(options, *catalog, programName, true);
    }

    int
    RunForkedWorker(const Options &options,
                    const Catalog &catalog,
                    const std::string &programName)
    {
        return RunWorkerLoop(options, catalog, programName, false);
    }
} // namespace Progmasoft::Catch3::Runner
