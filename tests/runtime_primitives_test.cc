#include "EventLoop.h"
#include "EventLoopThread.h"
#include "TimerId.h"
#include "rpcexecutor.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <future>
#include <iostream>
#include <mutex>
#include <stdexcept>

int main()
{
    {
        mprpc::RpcExecutor executor(1, 1, "runtime-test");
        std::mutex mutex;
        std::condition_variable started_condition;
        std::condition_variable release_condition;
        bool started = false;
        bool release = false;
        assert(executor.Submit([&] {
            {
                std::lock_guard<std::mutex> lock(mutex);
                started = true;
            }
            started_condition.notify_one();
            std::unique_lock<std::mutex> lock(mutex);
            release_condition.wait(lock, [&] { return release; });
        }));
        {
            std::unique_lock<std::mutex> lock(mutex);
            assert(started_condition.wait_for(
                lock, std::chrono::seconds(2), [&] { return started; }));
        }

        std::promise<void> queued_completed;
        assert(executor.Submit([&] { queued_completed.set_value(); }));
        assert(!executor.Submit([] {}));
        {
            std::lock_guard<std::mutex> lock(mutex);
            release = true;
        }
        release_condition.notify_one();
        assert(queued_completed.get_future().wait_for(
                   std::chrono::seconds(2)) == std::future_status::ready);

        std::promise<void> throwing_started;
        std::promise<void> survived_exception;
        assert(executor.Submit([&] {
            throwing_started.set_value();
            throw std::runtime_error("expected executor test exception");
        }));
        assert(throwing_started.get_future().wait_for(
                   std::chrono::seconds(2)) == std::future_status::ready);
        assert(executor.Submit([&] { survived_exception.set_value(); }));
        assert(survived_exception.get_future().wait_for(
                   std::chrono::seconds(2)) == std::future_status::ready);
        executor.Shutdown(true, true);
        assert(!executor.Submit([] {}));
    }

    {
        // A user completion may destroy its owning Channel from a client
        // executor worker. The executor keeps its shared State alive until the
        // current worker returns instead of joining itself or using freed data.
        std::shared_ptr<mprpc::RpcExecutor> executor(
            new mprpc::RpcExecutor(1, 1, "self-destroy-test"));
        std::shared_ptr<mprpc::RpcExecutor> worker_owner = executor;
        std::promise<void> destroyed_from_worker;
        assert(executor->Submit([worker_owner, &destroyed_from_worker]() mutable {
            worker_owner.reset();
            destroyed_from_worker.set_value();
        }));
        // Release the caller-owned references only after Submit has returned.
        // The queued task keeps the executor alive and releases the final
        // reference from its worker thread without racing on one shared_ptr
        // object.
        worker_owner.reset();
        executor.reset();
        assert(destroyed_from_worker.get_future().wait_for(
                   std::chrono::seconds(2)) == std::future_status::ready);
        assert(!executor);
    }

    {
        EventLoopThread loop_thread;
        EventLoop *loop = loop_thread.startLoop();
        assert(loop != nullptr);

        std::atomic<int> repeat_count(0);
        std::atomic_bool cancelled_timer_fired(false);
        std::promise<void> repeated;
        std::promise<void> loop_survived_exception;
        std::promise<void> cancellation_checked;
        TimerId repeating;

        loop->runInLoop([&] {
            repeating = loop->runEvery(
                std::chrono::milliseconds(5),
                [&] {
                    if (++repeat_count == 3)
                    {
                        loop->cancel(repeating);
                        repeated.set_value();
                    }
                });
            loop->runAfter(std::chrono::milliseconds(1), [] {
                throw std::runtime_error("expected timer test exception");
            });
            loop->runAfter(std::chrono::milliseconds(15), [&] {
                loop_survived_exception.set_value();
            });
            const TimerId cancelled = loop->runAfter(
                std::chrono::milliseconds(30),
                [&] { cancelled_timer_fired = true; });
            loop->cancel(cancelled);
            loop->runAfter(std::chrono::milliseconds(50), [&] {
                assert(!cancelled_timer_fired.load());
                cancellation_checked.set_value();
            });
        });

        assert(repeated.get_future().wait_for(
                   std::chrono::seconds(2)) == std::future_status::ready);
        assert(loop_survived_exception.get_future().wait_for(
                   std::chrono::seconds(2)) == std::future_status::ready);
        assert(cancellation_checked.get_future().wait_for(
                   std::chrono::seconds(2)) == std::future_status::ready);
        assert(repeat_count.load() == 3);
    }

    {
        EventLoopThread failing_loop([](EventLoop *) {
            throw std::runtime_error("expected initialization exception");
        });
        bool threw = false;
        try
        {
            failing_loop.startLoop();
        }
        catch (const std::runtime_error &)
        {
            threw = true;
        }
        assert(threw);
    }

    std::cout << "runtime_primitives_test passed" << std::endl;
    return 0;
}
