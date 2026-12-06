// Cost of the Executor indirection, measured two ways:
//  1. erasure only: submissions into a single-threaded ring executor, comparing a direct call on
//     the concrete type, a call through Executor, and a std::function-based erasure that wraps
//     every task in a std::function<void()>;
//  2. end to end on a ThreadPool: trySubmitDetached(lambda) vs. Executor + owner-held Work.
#include <lux/cxx/concurrent/Executor.hpp>
#include <lux/cxx/concurrent/ThreadPool.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

namespace
{
    using Clock = std::chrono::steady_clock;
    using lux::cxx::Executor;
    using lux::cxx::Work;
    using lux::cxx::WorkItem;

    struct NopWork : WorkItem<NopWork>
    {
        std::uint64_t* counter{nullptr};

        void run() noexcept
        {
            ++*counter;
        }
    };

    /// Single-threaded executor: queues into a fixed ring, drain() runs everything queued.
    class RingExecutor
    {
    public:
        explicit RingExecutor(std::size_t capacity): ring_(capacity)
        {
        }

        bool trySubmit(Work& work) noexcept
        {
            if (size_ == ring_.size())
            {
                return false;
            }
            ring_[size_++] = &work;
            return true;
        }

        void drain() noexcept
        {
            for (std::size_t i = 0; i < size_; ++i)
            {
                ring_[i]->execute();
            }
            size_ = 0;
        }

    private:
        std::vector<Work*> ring_;
        std::size_t size_{0};
    };

    /// The same executor behind a std::function-based interface.
    class FunctionRingExecutor
    {
    public:
        explicit FunctionRingExecutor(std::size_t capacity): ring_(capacity)
        {
        }

        bool trySubmit(std::function<void()> task)
        {
            if (size_ == ring_.size())
            {
                return false;
            }
            ring_[size_++] = std::move(task);
            return true;
        }

        void drain()
        {
            for (std::size_t i = 0; i < size_; ++i)
            {
                ring_[i]();
                ring_[i] = nullptr;
            }
            size_ = 0;
        }

    private:
        std::vector<std::function<void()>> ring_;
        std::size_t size_{0};
    };
}

template<>
struct lux::cxx::ExecutorTraits<RingExecutor>
{
    static bool trySubmit(RingExecutor& executor, Work& work) noexcept
    {
        return executor.trySubmit(work);
    }
};

namespace
{
    template<typename F>
    double bestNsPerOp(std::size_t operations, F&& body)
    {
        double best = 1e300;
        for (int repeat = 0; repeat < 7; ++repeat)
        {
            const auto start = Clock::now();
            body();
            const std::chrono::duration<double, std::nano> elapsed = Clock::now() - start;
            best = std::min(best, elapsed.count() / static_cast<double>(operations));
        }
        return best;
    }

    void erasureOnly()
    {
        constexpr std::size_t kBatch = 1024;
        constexpr std::size_t kRounds = 2000;
        constexpr std::size_t kOps = kBatch * kRounds;
        std::uint64_t counter = 0;
        std::vector<NopWork> works(kBatch);
        for (auto& work : works)
        {
            work.counter = &counter;
        }

        RingExecutor ring(kBatch);
        const double direct = bestNsPerOp(
            kOps,
            [&]
            {
                for (std::size_t round = 0; round < kRounds; ++round)
                {
                    for (auto& work : works)
                    {
                        (void)ring.trySubmit(work);
                    }
                    ring.drain();
                }
            }
        );

        Executor executor = ring;
        const double erased = bestNsPerOp(
            kOps,
            [&]
            {
                for (std::size_t round = 0; round < kRounds; ++round)
                {
                    for (auto& work : works)
                    {
                        (void)executor.trySubmit(work);
                    }
                    ring.drain();
                }
            }
        );

        FunctionRingExecutor function_ring(kBatch);
        std::function<bool(std::function<void()>)> submit = [&function_ring](std::function<void()> task)
        {
            return function_ring.trySubmit(std::move(task));
        };
        const double function_small = bestNsPerOp(
            kOps,
            [&]
            {
                for (std::size_t round = 0; round < kRounds; ++round)
                {
                    for (std::size_t i = 0; i < kBatch; ++i)
                    {
                        (void)submit(
                            [&counter]
                            {
                                ++counter;
                            }
                        );
                    }
                    function_ring.drain();
                }
            }
        );

        // A capture the size of a typical job (shared_ptr + index + a few fields) no longer fits
        // std::function's small buffer on every standard library and allocates per task.
        struct Payload
        {
            std::shared_ptr<int> owner;
            std::uint64_t a{}, b{}, c{}, d{}, e{}, f{};
        };
        Payload payload{std::make_shared<int>(1)};
        const double function_large = bestNsPerOp(
            kOps,
            [&]
            {
                for (std::size_t round = 0; round < kRounds; ++round)
                {
                    for (std::size_t i = 0; i < kBatch; ++i)
                    {
                        (void)submit(
                            [&counter, payload]
                            {
                                counter += payload.a;
                            }
                        );
                    }
                    function_ring.drain();
                }
            }
        );

        std::printf("erasure only (submit + run, single thread), ns/op:\n");
        std::printf("  concrete executor, direct call      %6.2f\n", direct);
        std::printf("  lux::cxx::Executor + Work           %6.2f\n", erased);
        std::printf("  std::function, pointer capture      %6.2f\n", function_small);
        std::printf("  std::function, 64-byte capture      %6.2f\n", function_large);
        if (counter == 0)
        {
            std::printf("(unreachable)\n");
        }
    }

    struct PoolWork : WorkItem<PoolWork>
    {
        std::atomic<std::uint64_t>* counter{nullptr};
        std::atomic<bool> busy{false};

        void run() noexcept
        {
            counter->fetch_add(1, std::memory_order_relaxed);
            busy.store(false, std::memory_order_release);
        }
    };

    void endToEnd()
    {
        constexpr std::size_t kTasks = 1'000'000;
        constexpr std::size_t kSlots = 512;
        lux::cxx::ThreadPool pool(4, 1024);
        std::atomic<std::uint64_t> counter{0};

        const auto waitFor = [&counter](std::uint64_t target)
        {
            while (counter.load(std::memory_order_relaxed) < target)
            {
                std::this_thread::yield();
            }
        };

        std::uint64_t target = 0;
        const double detached = bestNsPerOp(
            kTasks,
            [&]
            {
                for (std::size_t i = 0; i < kTasks; ++i)
                {
                    auto* shared = &counter;
                    while (pool.trySubmitDetached(
                               [shared]() noexcept
                               {
                                   shared->fetch_add(1, std::memory_order_relaxed);
                               }
                           ) != lux::cxx::EQueuePushResult::ACCEPTED)
                    {
                        std::this_thread::yield();
                    }
                }
                target += kTasks;
                waitFor(target);
            }
        );

        std::vector<PoolWork> slots(kSlots);
        for (auto& slot : slots)
        {
            slot.counter = &counter;
        }

        // Same slot discipline as the Executor run below, so only the submission path differs.
        const double detached_slots = bestNsPerOp(
            kTasks,
            [&]
            {
                for (std::size_t i = 0; i < kTasks; ++i)
                {
                    auto& slot = slots[i % kSlots];
                    while (slot.busy.load(std::memory_order_acquire))
                    {
                        std::this_thread::yield();
                    }
                    slot.busy.store(true, std::memory_order_relaxed);
                    auto* work = &slot;
                    while (pool.trySubmitDetached(
                               [work]() noexcept
                               {
                                   work->run();
                               }
                           ) != lux::cxx::EQueuePushResult::ACCEPTED)
                    {
                        std::this_thread::yield();
                    }
                }
                target += kTasks;
                waitFor(target);
            }
        );

        const Executor executor = pool;
        const double erased = bestNsPerOp(
            kTasks,
            [&]
            {
                for (std::size_t i = 0; i < kTasks; ++i)
                {
                    auto& slot = slots[i % kSlots];
                    while (slot.busy.load(std::memory_order_acquire))
                    {
                        std::this_thread::yield();
                    }
                    slot.busy.store(true, std::memory_order_relaxed);
                    while (!executor.trySubmit(slot))
                    {
                        std::this_thread::yield();
                    }
                }
                target += kTasks;
                waitFor(target);
            }
        );

        std::printf("end to end, ThreadPool(4 workers, queue 1024), 1M tiny tasks, ns/task:\n");
        std::printf("  trySubmitDetached(lambda)           %6.2f\n", detached);
        std::printf("  trySubmitDetached(lambda) + slots   %6.2f\n", detached_slots);
        std::printf("  Executor + owner-held Work + slots  %6.2f\n", erased);
    }
}

int main()
{
    erasureOnly();
    endToEnd();
    return 0;
}
