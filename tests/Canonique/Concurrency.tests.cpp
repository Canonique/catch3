// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3.hpp>
#include <Canonique/Catch3/Concurrency.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>

namespace
{
    using Canonique::Catch3::ConcurrencyDefectKind;
    using Canonique::Catch3::ConcurrencyModel;
    using Canonique::Catch3::ConcurrencyOptions;
    using Canonique::Catch3::ControlledAtomic;
    using Canonique::Catch3::ControlledBarrier;
    using Canonique::Catch3::ControlledChannel;
    using Canonique::Catch3::ControlledCondVar;
    using Canonique::Catch3::ControlledMutex;
    using Canonique::Catch3::ControlledSemaphore;
    using Canonique::Catch3::CurrentLogicalThreadId;
    using Canonique::Catch3::DescribeConcurrencyResult;
    using Canonique::Catch3::ExplorationStrategy;
    using Canonique::Catch3::ExploreInterleavings;
    using Canonique::Catch3::FormatScheduleTrace;
    using Canonique::Catch3::InConcurrencyModel;
    using Canonique::Catch3::IsThreadSanitizerActive;
    using Canonique::Catch3::ReplayInterleaving;
    using Canonique::Catch3::RunConcurrencyStress;
    using Canonique::Catch3::RunConcurrencyStressWithState;
    using Canonique::Catch3::SharedCell;
    using Canonique::Catch3::StressOptions;
    using Canonique::Catch3::YieldPoint;
} // namespace

TEST_CASE("Concurrency: bounded-preemption DFS finds lost-update bug and "
          "replays trace deterministically",
          "[concurrency][canonique]")
{
    auto buggyModel = [](ConcurrencyModel &model) {
        auto counter = std::make_shared<ControlledAtomic<int>>(0, "counter");
        for (int index = 0; index < 2; ++index)
        {
            model.Thread("worker-" + std::to_string(index), [counter] {
                const int local = counter->Load();
                YieldPoint("after-load");
                counter->Store(local + 1);
            });
        }
        model.Invariant(
            [counter] {
                return counter->Load() == 2;
            },
            "counter must equal 2 after two increments");
    };

    ConcurrencyOptions options;
    options.strategy = ExplorationStrategy::kBoundedPreemptionDfs;
    options.maxPreemptions = 2;
    options.maxSchedules = 64;

    const auto result = ExploreInterleavings(buggyModel, options);
    REQUIRE_FALSE(result.passed);
    CHECK(result.defect == ConcurrencyDefectKind::kInvariantViolation);
    CHECK_FALSE(result.failingTrace.empty());
    CHECK(result.message.find("counter must equal 2") != std::string::npos);

    const auto replay = ReplayInterleaving(buggyModel, result.failingTrace);
    REQUIRE_FALSE(replay.passed);
    CHECK(replay.defect == ConcurrencyDefectKind::kInvariantViolation);
    CHECK(replay.failingTrace == result.failingTrace);
}

TEST_CASE("Concurrency: mutex-protected counter passes exhaustive DFS and "
          "CATCH3_CONCURRENCY_REQUIRE",
          "[concurrency][canonique]")
{
    auto safeModel = [](ConcurrencyModel &model) {
        auto mutex = std::make_shared<ControlledMutex>("counter.mutex");
        auto cell = std::make_shared<SharedCell<int>>(0, "counter");

        for (int index = 0; index < 2; ++index)
        {
            model.Thread("inc-" + std::to_string(index), [mutex, cell] {
                std::scoped_lock<ControlledMutex> guard(*mutex);
                const int value = cell->Read();
                YieldPoint("inside-cs");
                cell->Write(value + 1);
            });
        }

        model.Invariant(
            [cell] {
                return cell->Inspect() == 2;
            },
            "protected counter must equal 2");
    };

    ConcurrencyOptions options;
    options.strategy = ExplorationStrategy::kBoundedPreemptionDfs;
    options.maxPreemptions = 2;
    options.maxSchedules = 128;

    const auto result = ExploreInterleavings(safeModel, options);
    CATCH3_CONCURRENCY_REQUIRE(result);
    CATCH3_CONCURRENCY_CHECK(result);
    CHECK(result.exhaustive);
    CHECK(result.schedulesExplored >= 2);
    CHECK(DescribeConcurrencyResult(result).find("passed")
          != std::string::npos);
}

TEST_CASE("Concurrency: wait-for-graph detects AB-BA mutex deadlock and "
          "self-deadlock",
          "[concurrency][canonique]")
{
    SECTION("AB-BA lock order inversion")
    {
        auto abbaModel = [](ConcurrencyModel &model) {
            auto firstMutex = std::make_shared<ControlledMutex>("M1");
            auto secondMutex = std::make_shared<ControlledMutex>("M2");

            model.Thread("A", [firstMutex, secondMutex] {
                std::scoped_lock<ControlledMutex> firstGuard(*firstMutex);
                YieldPoint("A-holds-M1");
                std::scoped_lock<ControlledMutex> secondGuard(*secondMutex);
            });
            model.Thread("B", [firstMutex, secondMutex] {
                std::scoped_lock<ControlledMutex> firstGuard(*secondMutex);
                YieldPoint("B-holds-M2");
                std::scoped_lock<ControlledMutex> secondGuard(*firstMutex);
            });
        };

        ConcurrencyOptions options;
        options.strategy = ExplorationStrategy::kBoundedPreemptionDfs;
        options.maxPreemptions = 2;
        options.maxSchedules = 64;

        const auto result = ExploreInterleavings(abbaModel, options);
        REQUIRE_FALSE(result.passed);
        CHECK(result.defect == ConcurrencyDefectKind::kDeadlock);
        CHECK(result.message.find("wait-for cycle") != std::string::npos);
        CHECK(result.message.find("M1") != std::string::npos);
        CHECK(result.message.find("M2") != std::string::npos);

        const auto replayed
            = ReplayInterleaving(abbaModel, result.failingTrace);
        CHECK_FALSE(replayed.passed);
        CHECK(replayed.defect == ConcurrencyDefectKind::kDeadlock);
    }

    SECTION("Non-recursive mutex self-deadlock")
    {
        auto selfDeadlock = [](ConcurrencyModel &model) {
            auto mutex = std::make_shared<ControlledMutex>("Solo");
            model.Thread("Self", [mutex] {
                mutex->Lock();
                mutex->Lock();
                mutex->Unlock();
                mutex->Unlock();
            });
        };

        const auto result = ExploreInterleavings(selfDeadlock);
        REQUIRE_FALSE(result.passed);
        CHECK(result.defect == ConcurrencyDefectKind::kDeadlock);
        CHECK(result.message.find("recursive lock") != std::string::npos);
    }

    SECTION("Unlock without ownership reports kLockMisuse")
    {
        auto misuse = [](ConcurrencyModel &model) {
            auto mutex = std::make_shared<ControlledMutex>("WrongUnlock");
            model.Thread("Bad", [mutex] {
                mutex->Unlock();
            });
        };

        const auto result = ExploreInterleavings(misuse);
        REQUIRE_FALSE(result.passed);
        CHECK(result.defect == ConcurrencyDefectKind::kLockMisuse);
    }
}

TEST_CASE("Concurrency: SharedCell vector-clock data-race detection catches "
          "unsynchronized accesses and allows synchronized ones",
          "[concurrency][canonique]")
{
    SECTION("Unsynchronized write-write race is caught")
    {
        auto raceModel = [](ConcurrencyModel &model) {
            auto cell = std::make_shared<SharedCell<int>>(0, "unsynced");
            model.Thread("WriterA", [cell] {
                cell->Write(1);
            });
            model.Thread("WriterB", [cell] {
                cell->Write(2);
            });
        };

        const auto result = ExploreInterleavings(raceModel);
        REQUIRE_FALSE(result.passed);
        CHECK(result.defect == ConcurrencyDefectKind::kDataRace);
        CHECK(result.message.find("unsynced") != std::string::npos);
    }

    SECTION("Unsynchronized read-write race is caught")
    {
        auto readWriteRace = [](ConcurrencyModel &model) {
            auto cell = std::make_shared<SharedCell<int>>(10, "payload");
            model.Thread("Writer", [cell] {
                cell->Write(42);
            });
            model.Thread("Reader", [cell] {
                (void)cell->Read();
            });
        };

        const auto result = ExploreInterleavings(readWriteRace);
        REQUIRE_FALSE(result.passed);
        CHECK(result.defect == ConcurrencyDefectKind::kDataRace);
        CHECK(result.message.find("payload") != std::string::npos);
    }

    SECTION("Concurrent reads without concurrent writes are race-free")
    {
        auto readersOnly = [](ConcurrencyModel &model) {
            auto cell = std::make_shared<SharedCell<int>>(99, "readonly");
            auto sum = std::make_shared<ControlledAtomic<int>>(0);
            for (int index = 0; index < 2; ++index)
            {
                model.Thread("Reader-" + std::to_string(index), [cell, sum] {
                    sum->FetchAdd(cell->Read());
                });
            }
            model.Invariant([sum] {
                return sum->Load() == 198;
            });
        };

        const auto result = ExploreInterleavings(readersOnly);
        CATCH3_CONCURRENCY_REQUIRE(result);
    }

    SECTION("Release-acquire atomic synchronizes SharedCell publication")
    {
        auto publishModel = [](ConcurrencyModel &model) {
            auto data = std::make_shared<SharedCell<int>>(0, "published");
            auto ready
                = std::make_shared<ControlledAtomic<bool>>(false, "ready");
            auto observed = std::make_shared<ControlledAtomic<int>>(-1);

            model.Thread("Producer", [data, ready] {
                data->Write(777);
                ready->Store(true, std::memory_order_release);
            });
            model.Thread("Consumer", [data, ready, observed] {
                if (ready->Load(std::memory_order_acquire))
                {
                    observed->Store(data->Read());
                }
            });
            model.Invariant([observed] {
                const int value = observed->Load();
                return value == -1 || value == 777;
            });
        };

        const auto result = ExploreInterleavings(publishModel);
        CATCH3_CONCURRENCY_REQUIRE(result);
    }

    SECTION("Relaxed atomic does NOT synchronize SharedCell publication")
    {
        auto brokenPublish = [](ConcurrencyModel &model) {
            auto data = std::make_shared<SharedCell<int>>(0, "relaxed_data");
            auto ready
                = std::make_shared<ControlledAtomic<bool>>(false, "ready");

            model.Thread("Producer", [data, ready] {
                data->Write(777);
                ready->Store(true, std::memory_order_relaxed);
            });
            model.Thread("Consumer", [data, ready] {
                if (ready->Load(std::memory_order_relaxed))
                {
                    (void)data->Read();
                }
            });
        };

        const auto result = ExploreInterleavings(brokenPublish);
        REQUIRE_FALSE(result.passed);
        CHECK(result.defect == ConcurrencyDefectKind::kDataRace);
    }
}

TEST_CASE("Concurrency: CondVar, Semaphore, Barrier, and Channel synchronize "
          "and detect deadlocks",
          "[concurrency][canonique]")
{
    SECTION("ControlledChannel producer-consumer is race-free and complete")
    {
        auto channelModel = [](ConcurrencyModel &model) {
            auto channel = std::make_shared<ControlledChannel<int>>(1, "jobs");
            auto total = std::make_shared<SharedCell<int>>(0, "total");

            model.Thread("Producer", [channel] {
                CHECK(channel->Send(10));
                CHECK(channel->Send(20));
                channel->Close();
            });
            model.Thread("Consumer", [channel, total] {
                int sum = 0;
                while (auto item = channel->Receive())
                {
                    sum += *item;
                }
                total->Write(sum);
            });
            model.Invariant([total] {
                return total->Inspect() == 30;
            });
        };

        const auto result = ExploreInterleavings(channelModel);
        CATCH3_CONCURRENCY_REQUIRE(result);
    }

    SECTION("ControlledSemaphore and ControlledBarrier establish "
            "happens-before")
    {
        auto syncModel = [](ConcurrencyModel &model) {
            auto semaphore = std::make_shared<ControlledSemaphore>(0, "signal");
            auto barrier = std::make_shared<ControlledBarrier>(2, "phase");
            auto cell = std::make_shared<SharedCell<int>>(0, "handoff");

            model.Thread("T0", [semaphore, barrier, cell] {
                cell->Write(5);
                semaphore->Release();
                barrier->ArriveAndWait();
                cell->Write(cell->Read() + 1);
            });
            model.Thread("T1", [semaphore, barrier, cell] {
                semaphore->Acquire();
                CHECK(cell->Read() == 5);
                barrier->ArriveAndWait();
            });
            model.Invariant([cell] {
                return cell->Inspect() == 6;
            });
        };

        const auto result = ExploreInterleavings(syncModel);
        CATCH3_CONCURRENCY_REQUIRE(result);
    }

    SECTION("Missing CondVar notification triggers deadlock detection")
    {
        auto lostWakeup = [](ConcurrencyModel &model) {
            auto mutex = std::make_shared<ControlledMutex>("m");
            auto condVar = std::make_shared<ControlledCondVar>("cv");
            auto done = std::make_shared<bool>(false);

            model.Thread("Waiter", [mutex, condVar, done] {
                std::unique_lock<ControlledMutex> lock(*mutex);
                condVar->Wait(lock, [done] {
                    return *done;
                });
            });
            model.Thread("ForgetfulNotifier", [] {
                YieldPoint("no-notify");
            });
        };

        const auto result = ExploreInterleavings(lostWakeup);
        REQUIRE_FALSE(result.passed);
        CHECK(result.defect == ConcurrencyDefectKind::kDeadlock);
        CHECK(result.message.find("cv") != std::string::npos);
    }
}

TEST_CASE("Concurrency: PCT exploration, livelock detection, thread "
          "exceptions, and logical thread introspection",
          "[concurrency][canonique]")
{
    SECTION("PCT finds depth-2 bug deterministically with fixed seed")
    {
        auto bugModel = [](ConcurrencyModel &model) {
            auto shared = std::make_shared<ControlledAtomic<int>>(0);
            model.Thread("T0", [shared] {
                const int value = shared->Load();
                YieldPoint();
                shared->Store(value + 1);
            });
            model.Thread("T1", [shared] {
                const int value = shared->Load();
                YieldPoint();
                shared->Store(value + 1);
            });
            model.Invariant([shared] {
                return shared->Load() == 2;
            });
        };

        ConcurrencyOptions options;
        options.strategy = ExplorationStrategy::kPctRandom;
        options.bugDepth = 2;
        options.maxSchedules = 64;
        options.seed = 0x123456789ABCDEF0ULL;

        const auto firstRun = ExploreInterleavings(bugModel, options);
        const auto secondRun = ExploreInterleavings(bugModel, options);
        REQUIRE_FALSE(firstRun.passed);
        CHECK(firstRun.defect == ConcurrencyDefectKind::kInvariantViolation);
        CHECK(firstRun.failingSchedule == secondRun.failingSchedule);
        CHECK(firstRun.failingTrace == secondRun.failingTrace);
        CHECK(firstRun.replaySeed == secondRun.replaySeed);
    }

    SECTION("Step limit detects livelock")
    {
        auto spinModel = [](ConcurrencyModel &model) {
            model.Thread("Spinner", [] {
                while (true)
                {
                    YieldPoint("spin");
                }
            });
        };

        ConcurrencyOptions options;
        options.maxStepsPerSchedule = 25;
        options.maxSchedules = 4;

        const auto result = ExploreInterleavings(spinModel, options);
        REQUIRE_FALSE(result.passed);
        CHECK(result.defect == ConcurrencyDefectKind::kLivelock);
    }

    SECTION("Uncaught worker exception is reported as kThreadException")
    {
        auto throwModel = [](ConcurrencyModel &model) {
            model.Thread("Boom", [] {
                throw std::runtime_error("worker exploded");
            });
        };

        const auto result = ExploreInterleavings(throwModel);
        REQUIRE_FALSE(result.passed);
        CHECK(result.defect == ConcurrencyDefectKind::kThreadException);
        CHECK(result.message.find("worker exploded") != std::string::npos);
    }

    SECTION("Logical thread introspection outside and inside model")
    {
        CHECK_FALSE(InConcurrencyModel());
        CHECK_FALSE(CurrentLogicalThreadId().has_value());

        auto introspect = [](ConcurrencyModel &model) {
            auto seen = std::make_shared<ControlledAtomic<int>>(0);
            for (int index = 0; index < 2; ++index)
            {
                model.Thread([seen, index] {
                    CHECK(InConcurrencyModel());
                    const auto threadId = CurrentLogicalThreadId();
                    REQUIRE(threadId.has_value());
                    CHECK(*threadId == static_cast<std::size_t>(index));
                    seen->FetchAdd(1);
                });
            }
            model.Invariant([seen] {
                return seen->Load() == 2;
            });
        };

        const auto result = ExploreInterleavings(introspect);
        CATCH3_CONCURRENCY_REQUIRE(result);
        CHECK(FormatScheduleTrace({ 0, 1, 0 }) == "[0, 1, 0]");
    }
}

TEST_CASE("Concurrency: real multi-thread stress mode and TSan-clean fallback "
          "primitives",
          "[concurrency][canonique]")
{
    SECTION("ControlledMutex and ControlledChannel work outside a model")
    {
        ControlledMutex mutex("standalone");
        {
            std::scoped_lock<ControlledMutex> guard(mutex);
            CHECK_FALSE(mutex.TryLock());
        }
        CHECK(mutex.TryLock());
        mutex.Unlock();

        ControlledChannel<int> channel(2, "standalone");
        CHECK(channel.TrySend(1));
        CHECK(channel.TrySend(2));
        CHECK_FALSE(channel.TrySend(3));
        CHECK(channel.TryReceive() == 1);
        CHECK(channel.TryReceive() == 2);
        channel.Close();
        CHECK_FALSE(channel.Receive().has_value());
    }

    SECTION("RunConcurrencyStressWithState passes synchronized concurrent "
            "updates cleanly under TSan")
    {
        struct State final
        {
            std::mutex mutex;
            int total = 0;
        };

        StressOptions options;
        options.iterations = 30;
        options.threads = 4;
        options.maxIterationsUnderTsan = 12;

        const auto result = RunConcurrencyStressWithState(
            [] {
                return std::make_shared<State>();
            },
            [](std::shared_ptr<State> &state, std::size_t, std::uint64_t) {
                for (int step = 0; step < 10; ++step)
                {
                    std::scoped_lock<std::mutex> guard(state->mutex);
                    ++state->total;
                }
            },
            [](const std::shared_ptr<State> &state) {
                return state->total == 40;
            },
            options);

        CHECK(result.passed);
        CHECK_FALSE(result.timedOut);
        CHECK(result.threadSanitizerActive == IsThreadSanitizerActive());
        CHECK(result.iterationsRun == (IsThreadSanitizerActive() ? 12U : 30U));
    }

    SECTION("RunConcurrencyStress reports worker exception cleanly")
    {
        StressOptions options;
        options.iterations = 10;
        options.threads = 2;

        const auto result = RunConcurrencyStress(
            [](std::size_t iteration, std::size_t threadIndex, std::uint64_t) {
                if (iteration == 2 && threadIndex == 1)
                {
                    throw std::runtime_error("stress failure");
                }
            },
            {},
            options);

        CHECK_FALSE(result.passed);
        CHECK(result.failedIteration == 2);
        CHECK(result.failureMessage.find("stress failure")
              != std::string::npos);
    }
}
