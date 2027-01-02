// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3.hpp>
#include <Canonique/Catch3/Async.hpp>
#include <chrono>
#include <cstddef>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
    using namespace std::chrono_literals;
    using Canonique::Catch3::AsyncCancelledError;
    using Canonique::Catch3::AsyncClock;
    using Canonique::Catch3::AsyncExecutor;
    using Canonique::Catch3::AsyncFuture;
    using Canonique::Catch3::AsyncPromise;
    using Canonique::Catch3::AsyncTimeoutError;
    using Canonique::Catch3::AsyncWaitOptions;
    using Canonique::Catch3::Await;
    using Canonique::Catch3::AwaitCalls;
    using Canonique::Catch3::AwaitUntil;
    using Canonique::Catch3::CallbackProbe;
    using Canonique::Catch3::ExpectNeverReady;
    using Canonique::Catch3::MakeDelayedFuture;
    using Canonique::Catch3::MakeFailedFuture;
    using Canonique::Catch3::MakeReadyFuture;
    using Canonique::Catch3::WhenAll;
    using Canonique::Catch3::WhenAny;

    TEST_CASE("VirtualClock NextTimerTime, AdvanceNext, and AdvanceNextBefore",
              "[async][virtual-clock]")
    {
        AsyncClock::Scope scope;

        CHECK_FALSE(AsyncClock::NextTimerTime().has_value());
        CHECK_FALSE(AsyncClock::AdvanceNext());
        CHECK_FALSE(AsyncClock::AdvanceNextBefore(AsyncClock::now() + 10ms));

        std::vector<int> order;
        AsyncClock::After(30ms, [&] {
            order.push_back(2);
        });
        AsyncClock::After(10ms, [&] {
            order.push_back(1);
        });

        const auto firstDue = AsyncClock::NextTimerTime();
        REQUIRE(firstDue.has_value());
        CHECK(*firstDue == AsyncClock::time_point{} + 10ms);

        CHECK_FALSE(
            AsyncClock::AdvanceNextBefore(AsyncClock::time_point{} + 5ms));
        CHECK(AsyncClock::now() == AsyncClock::time_point{});
        CHECK(order.empty());

        CHECK(AsyncClock::AdvanceNextBefore(AsyncClock::time_point{} + 15ms));
        CHECK(AsyncClock::now() == AsyncClock::time_point{} + 10ms);
        CHECK(order == std::vector<int>{ 1 });

        CHECK_THROWS_AS(
            AsyncClock::AdvanceNextBefore(AsyncClock::time_point{} + 5ms),
            std::invalid_argument);

        CHECK(AsyncClock::AdvanceNext());
        CHECK(AsyncClock::now() == AsyncClock::time_point{} + 30ms);
        CHECK(order == std::vector<int>{ 1, 2 });
        CHECK_FALSE(AsyncClock::AdvanceNext());
    }

    TEST_CASE("AsyncPromise and AsyncFuture resolve values, exceptions, and "
              "cancellation",
              "[async][future]")
    {
        AsyncClock::Scope scope;

        SECTION("value resolution and TryGet")
        {
            AsyncPromise<int> promise;
            auto future = promise.GetFuture();

            CHECK(future.Valid());
            CHECK_FALSE(future.IsReady());
            CHECK_FALSE(future.HasValue());
            CHECK_FALSE(future.TryGet().has_value());
            CHECK_THROWS_AS(future.Get(), std::logic_error);

            int notified = 0;
            future.OnComplete([&] {
                ++notified;
            });
            promise.SetValue(42);

            CHECK(future.IsReady());
            CHECK(future.HasValue());
            CHECK(notified == 1);
            CHECK(future.TryGet() == 42);
            CHECK(future.Get() == 42);
            CHECK_FALSE(promise.TrySetValue(99));
            CHECK_THROWS_AS(promise.SetValue(99), std::logic_error);

            // OnComplete after resolution runs immediately.
            future.OnComplete([&] {
                ++notified;
            });
            CHECK(notified == 2);
        }

        SECTION("void promise and future")
        {
            AsyncPromise<void> promise;
            auto future = promise.GetFuture();
            CHECK(future.Valid());
            CHECK_FALSE(future.IsReady());

            promise.SetValue();
            CHECK(future.IsReady());
            CHECK(future.HasValue());
            CHECK_NOTHROW(future.Get());
            CHECK_FALSE(promise.TrySetValue());
        }

        SECTION("exception resolution")
        {
            auto failed = MakeFailedFuture<int>(
                std::make_exception_ptr(std::runtime_error("boom")));
            CHECK(failed.IsReady());
            CHECK(failed.HasException());
            CHECK_FALSE(failed.HasValue());
            CHECK_FALSE(failed.TryGet().has_value());
            CHECK_THROWS_WITH(failed.Get(), "boom");
        }

        SECTION("cancellation")
        {
            AsyncPromise<std::string> promise;
            auto future = promise.GetFuture();
            CHECK(promise.Cancel());
            CHECK(future.IsReady());
            CHECK(future.IsCancelled());
            CHECK_THROWS_AS(future.Get(), AsyncCancelledError);
        }
    }

    TEST_CASE(
        "AsyncFuture::Then chains values, void, exceptions, and cancellation",
        "[async][future][then]")
    {
        AsyncClock::Scope scope;

        auto chained = MakeDelayedFuture(25ms,
                                         [] {
                                             return 10;
                                         })
                           .Then([](int value) {
                               return value * 3;
                           })
                           .Then([](int value) {
                               return std::to_string(value + 1);
                           });

        CHECK_FALSE(chained.IsReady());
        CHECK(Await(chained, 100ms) == "31");
        CHECK(AsyncClock::now() == AsyncClock::time_point{} + 25ms);

        int sideEffect = 0;
        auto voidChain = MakeDelayedFuture(10ms, [&] {
                             sideEffect = 5;
                         }).Then([&] {
            return sideEffect * 2;
        });
        CHECK(Await(voidChain, 50ms) == 10);

        auto failing = MakeReadyFuture(7).Then([](int) -> int {
            throw std::runtime_error("stage failed");
        });
        CHECK_THROWS_WITH(Await(failing, 10ms), "stage failed");

        AsyncPromise<int> cancelledPromise;
        auto cancelledChain = cancelledPromise.GetFuture().Then([](int x) {
            return x + 1;
        });
        cancelledPromise.Cancel();
        CHECK(cancelledChain.IsCancelled());
        CHECK_THROWS_AS(Await(cancelledChain, 10ms), AsyncCancelledError);
    }

    TEST_CASE("WhenAll and WhenAny compose delayed futures on VirtualClock",
              "[async][combinators]")
    {
        AsyncClock::Scope scope;

        SECTION("WhenAll gathers values in input order")
        {
            std::vector<AsyncFuture<int>> inputs;
            inputs.push_back(MakeDelayedFuture(50ms, [] {
                return 1;
            }));
            inputs.push_back(MakeDelayedFuture(10ms, [] {
                return 2;
            }));
            inputs.push_back(MakeDelayedFuture(30ms, [] {
                return 3;
            }));

            auto all = WhenAll(inputs);
            const auto values = Await(all, 100ms);
            CHECK(values == std::vector<int>{ 1, 2, 3 });
            CHECK(AsyncClock::now() == AsyncClock::time_point{} + 50ms);
        }

        SECTION("WhenAll empty and void")
        {
            CHECK(Await(WhenAll(std::vector<AsyncFuture<int>>{}), 1ms).empty());

            std::vector<AsyncFuture<void>> voidInputs;
            int done = 0;
            voidInputs.push_back(MakeDelayedFuture(15ms, [&] {
                ++done;
            }));
            voidInputs.push_back(MakeDelayedFuture(5ms, [&] {
                ++done;
            }));
            Await(WhenAll(voidInputs), 50ms);
            CHECK(done == 2);
            CHECK(AsyncClock::now() == AsyncClock::time_point{} + 15ms);
        }

        SECTION("WhenAny resolves with earliest completing future")
        {
            std::vector<AsyncFuture<std::string>> inputs;
            inputs.push_back(MakeDelayedFuture(80ms, [] {
                return std::string("slow");
            }));
            inputs.push_back(MakeDelayedFuture(20ms, [] {
                return std::string("fast");
            }));
            inputs.push_back(MakeDelayedFuture(40ms, [] {
                return std::string("medium");
            }));

            const auto winner = Await(WhenAny(inputs), 100ms);
            CHECK(winner.first == 1);
            CHECK(winner.second == "fast");
            CHECK(AsyncClock::now() == AsyncClock::time_point{} + 20ms);
        }

        SECTION("WhenAny void and empty validation")
        {
            CHECK_THROWS_AS(WhenAny(std::vector<AsyncFuture<int>>{}),
                            std::invalid_argument);
            CHECK_THROWS_AS(WhenAny(std::vector<AsyncFuture<void>>{}),
                            std::invalid_argument);

            std::vector<AsyncFuture<void>> inputs;
            inputs.push_back(MakeDelayedFuture(40ms, [] {
            }));
            inputs.push_back(MakeDelayedFuture(12ms, [] {
            }));
            CHECK(Await(WhenAny(inputs), 50ms) == 1);
            CHECK(AsyncClock::now() == AsyncClock::time_point{} + 12ms);
        }
    }

    TEST_CASE("CallbackProbe captures callbacks and timestamps on VirtualClock",
              "[async][callbacks]")
    {
        AsyncClock::Scope scope;

        CallbackProbe<int, std::string> probe;
        CHECK_FALSE(probe.WasCalled());
        CHECK(probe.CallCount() == 0);
        CHECK_FALSE(probe.LastCall().has_value());

        auto handler = probe.Handler();
        AsyncClock::After(10ms, [handler] {
            handler(1, "first");
        });
        AsyncClock::After(25ms, [handler] {
            handler(2, "second");
        });

        const auto first = Await(probe, 50ms);
        CHECK(first.Timestamp == AsyncClock::time_point{} + 10ms);
        CHECK(first.Arg<0>() == 1);
        CHECK(first.Arg<1>() == "first");

        const auto both = AwaitCalls(probe, 2, 50ms);
        REQUIRE(both.size() == 2);
        CHECK(both[1].Timestamp == AsyncClock::time_point{} + 25ms);
        CHECK(both[1].Arg<0>() == 2);
        CHECK(both[1].Arg<1>() == "second");

        probe.Reset();
        CHECK(probe.CallCount() == 0);

        CallbackProbe<> signal;
        AsyncClock::After(5ms, signal.Handler());
        const auto hit = Await(signal, 20ms);
        CHECK(hit.Timestamp == AsyncClock::time_point{} + 30ms);
    }

    TEST_CASE("AsyncExecutor posts, cancels, and drains virtual tasks",
              "[async][executor]")
    {
        AsyncClock::Scope scope;
        AsyncExecutor executor;

        std::vector<std::string> log;
        executor.Post([&] {
            log.push_back("immediate");
        });
        const auto cancelled = executor.PostAfter(10ms, [&] {
            log.push_back("cancelled");
        });
        executor.PostAfter(20ms, [&] {
            log.push_back("later");
        });
        CHECK(executor.Cancel(cancelled));
        CHECK(executor.Pending() == 2);

        executor.RunPending();
        CHECK(log == std::vector<std::string>{ "immediate" });

        auto computed = executor.PostAfterAsync(15ms, [] {
            return 123;
        });
        CHECK(Await(computed, 50ms) == 123);

        executor.RunUntilIdle();
        CHECK(log == std::vector<std::string>{ "immediate", "later" });
        CHECK(executor.Pending() == 0);
    }

    TEST_CASE("Await supports std::future, std::shared_future, fixed steps, "
              "and timeouts",
              "[async][std-future][timeout]")
    {
        AsyncClock::Scope scope;

        SECTION("std::future resolved by VirtualClock timer")
        {
            std::promise<int> promise;
            auto future = promise.get_future();
            AsyncClock::After(100ms, [&promise] {
                promise.set_value(77);
            });

            CHECK(Await(future, 1s) == 77);
            CHECK(AsyncClock::now() == AsyncClock::time_point{} + 100ms);
        }

        SECTION("std::shared_future resolved by background thread")
        {
            std::promise<std::string> promise;
            std::shared_future<std::string> shared
                = promise.get_future().share();
            std::thread worker([&promise] {
                std::this_thread::sleep_for(5ms);
                promise.set_value("from-thread");
            });

            AsyncWaitOptions options;
            options.Timeout = 10ms;
            options.RealTimeout = 2s;
            CHECK(Await(shared, options) == "from-thread");
            worker.join();
        }

        SECTION("AwaitUntil with fixed Step and timeout error details")
        {
            int ticks = 0;
            AsyncClock::After(30ms, [&] {
                ticks = 1;
            });

            AsyncWaitOptions stepped;
            stepped.Timeout = 100ms;
            stepped.Step = 10ms;
            const auto elapsed = AwaitUntil(
                [&] {
                    return ticks == 1;
                },
                stepped);
            CHECK(elapsed == 30ms);

            AsyncClock::After(500ms, [&] {
                ticks = 2;
            });
            try
            {
                (void)AwaitUntil(
                    [&] {
                        return ticks == 2;
                    },
                    100ms);
                FAIL("Expected AsyncTimeoutError");
            }
            catch (const AsyncTimeoutError &error)
            {
                CHECK(error.VirtualElapsed() == 100ms);
                CHECK(error.Timeout() == 100ms);
                CHECK(error.PendingTimers() == 1);
            }
        }

        SECTION("Runaway zero-delay timer hits MaxSteps guard")
        {
            std::function<void()> loop;
            loop = [&] {
                AsyncClock::After(0ns, loop);
            };
            AsyncClock::After(0ns, loop);

            AsyncWaitOptions options;
            options.Timeout = 10ms;
            options.MaxSteps = 25;
            CHECK_THROWS_AS(AwaitUntil(
                                [] {
                                    return false;
                                },
                                options),
                            AsyncTimeoutError);
        }
    }

    TEST_CASE("ExpectNeverReady checks absence of early completion across "
              "virtual time",
              "[async][never-ready]")
    {
        AsyncClock::Scope scope;

        auto late = MakeDelayedFuture(200ms, [] {
            return 1;
        });
        CHECK(ExpectNeverReady(late, 100ms));
        CHECK_FALSE(late.IsReady());
        CHECK_FALSE(ExpectNeverReady(late, 150ms));
        CHECK(late.IsReady());

        CallbackProbe<int> probe;
        AsyncClock::After(50ms, [handler = probe.Handler()] {
            handler(9);
        });
        CHECK(ExpectNeverReady(probe, 40ms));
        CHECK_FALSE(ExpectNeverReady(probe, 20ms));
    }

    TEST_CASE("CATCH3_AWAIT macros verify completion and timeout",
              "[async][macros]")
    {
        AsyncClock::Scope scope;

        auto readySoon = MakeDelayedFuture(40ms, [] {
            return 1;
        });
        CATCH3_AWAIT_REQUIRE(readySoon, 100ms);

        CallbackProbe<> ping;
        AsyncClock::After(10ms, ping.Handler());
        CATCH3_AWAIT_CHECK(ping, 50ms);

        auto tooLate = MakeDelayedFuture(500ms, [] {
            return 2;
        });
        CATCH3_AWAIT_TIMEOUT_REQUIRE(tooLate, 100ms);
        CATCH3_AWAIT_TIMEOUT_CHECK(
            [] {
                return false;
            },
            25ms);
    }

    TEST_CASE("AsyncWaitOptions validation rejects invalid arguments",
              "[async][validation]")
    {
        AsyncClock::Scope scope;

        AsyncWaitOptions negTimeout;
        negTimeout.Timeout = -1ms;
        CHECK_THROWS_AS(AwaitUntil(
                            [] {
                                return false;
                            },
                            negTimeout),
                        std::invalid_argument);

        AsyncWaitOptions badStep;
        badStep.Step = 0ms;
        CHECK_THROWS_AS(AwaitUntil(
                            [] {
                                return false;
                            },
                            badStep),
                        std::invalid_argument);

        AsyncWaitOptions zeroSteps;
        zeroSteps.MaxSteps = 0;
        CHECK_THROWS_AS(AwaitUntil(
                            [] {
                                return false;
                            },
                            zeroSteps),
                        std::invalid_argument);

        AsyncWaitOptions negReal;
        negReal.RealTimeout = -5ms;
        CHECK_THROWS_AS(AwaitUntil(
                            [] {
                                return false;
                            },
                            negReal),
                        std::invalid_argument);

        AsyncWaitOptions badPoll;
        badPoll.RealPollInterval = 0us;
        CHECK_THROWS_AS(AwaitUntil(
                            [] {
                                return false;
                            },
                            badPoll),
                        std::invalid_argument);

        AsyncFuture<int> empty;
        CHECK_THROWS_AS(Await(empty, 10ms), std::invalid_argument);
    }
} // namespace
