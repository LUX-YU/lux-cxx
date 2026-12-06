#include <lux/cxx/concurrent/CompletionFlag.hpp>
#include <lux/cxx/concurrent/Executor.hpp>
#include <lux/cxx/concurrent/ThreadPool.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <new>
#include <thread>
#include <type_traits>

#define CHECK(condition)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(condition))                                                                                              \
        {                                                                                                              \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                                  \
            std::abort();                                                                                              \
        }                                                                                                              \
    } while (false)

namespace
{
    std::atomic<bool> g_track_allocations{false};
    std::atomic<std::size_t> g_allocation_count{0};
}

void* operator new(std::size_t size)
{
    if (g_track_allocations.load(std::memory_order_relaxed))
    {
        g_allocation_count.fetch_add(1, std::memory_order_relaxed);
    }
    if (void* memory = std::malloc(size == 0 ? 1 : size))
    {
        return memory;
    }
    throw std::bad_alloc{};
}

void operator delete(void* memory) noexcept
{
    std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept
{
    std::free(memory);
}

namespace
{
    using lux::cxx::CompletionFlag;
    using lux::cxx::Executor;
    using lux::cxx::ThreadPool;
    using lux::cxx::Work;
    using lux::cxx::WorkItem;

    struct CountingWork : WorkItem<CountingWork>
    {
        std::atomic<int>* counter{nullptr};
        std::atomic<int> runs{0};
        std::thread::id thread;
        CompletionFlag done;

        void run() noexcept
        {
            thread = std::this_thread::get_id();
            runs.fetch_add(1, std::memory_order_relaxed);
            if (counter != nullptr)
            {
                counter->fetch_add(1, std::memory_order_relaxed);
            }
            done.set();
        }
    };

    /// Holds a worker until released, so queue states can be set up deterministically.
    class GateWork : public WorkItem<GateWork>
    {
    public:
        CompletionFlag started;
        CompletionFlag release;
        CompletionFlag done;

    private:
        friend class WorkItem<GateWork>;

        void run() noexcept
        {
            started.set();
            release.wait();
            done.set();
        }
    };

    /// A third-party executor adapted from outside: runs work immediately, reports no concurrency.
    struct SynchronousExecutor
    {
        int submissions{0};
    };
}

template<>
struct lux::cxx::ExecutorTraits<SynchronousExecutor>
{
    static bool trySubmit(SynchronousExecutor& executor, Work& work) noexcept
    {
        ++executor.submissions;
        work.execute();
        return true;
    }
};

static_assert(lux::cxx::TaskExecutor<ThreadPool>);
static_assert(lux::cxx::ExecutorWithConcurrency<ThreadPool>);
static_assert(lux::cxx::TaskExecutor<SynchronousExecutor>);
static_assert(!lux::cxx::ExecutorWithConcurrency<SynchronousExecutor>);
static_assert(!lux::cxx::TaskExecutor<int>);
static_assert(std::is_trivially_copyable_v<Executor>);
static_assert(sizeof(Executor) == 3 * sizeof(void*));
static_assert(std::is_nothrow_convertible_v<ThreadPool&, Executor>);
static_assert(std::is_nothrow_convertible_v<ThreadPool*, Executor>);
static_assert(!std::is_convertible_v<const ThreadPool&, Executor>);

namespace
{
    void testEmptyExecutor()
    {
        constexpr Executor empty;
        static_assert(!empty);
        const Executor from_null = static_cast<ThreadPool*>(nullptr);
        CHECK(!from_null);
        CHECK(empty.concurrency() == 0);

        CountingWork work;
        CHECK(!empty.trySubmit(work));
        CHECK(work.runs.load() == 0);
        empty.execute(work); // refused, so it runs here
        CHECK(work.runs.load() == 1);
        CHECK(work.thread == std::this_thread::get_id());
    }

    void testThreadPool()
    {
        ThreadPool pool(4, 64);
        const Executor executor = pool;
        CHECK(static_cast<bool>(executor));
        CHECK(executor.concurrency() == 4);
        CHECK(Executor(&pool).concurrency() == 4);

        constexpr int kWorks = 2000;
        std::atomic<int> counter{0};
        const auto works = std::make_unique<CountingWork[]>(kWorks);
        for (int i = 0; i < kWorks; ++i)
        {
            works[i].counter = &counter;
            while (!executor.trySubmit(works[i]))
            {
                std::this_thread::yield(); // FULL: bounded queue backpressure
            }
        }
        for (int i = 0; i < kWorks; ++i)
        {
            works[i].done.wait();
            CHECK(works[i].runs.load() == 1);
            CHECK(works[i].thread != std::this_thread::get_id());
        }
        CHECK(counter.load() == kWorks);
    }

    void testRefusedWorkIsUntouched()
    {
        ThreadPool pool(1, 1);
        const Executor executor = pool;
        GateWork gate;
        CHECK(executor.trySubmit(gate));
        gate.started.wait(); // the only worker is now busy and the queue is empty

        CountingWork queued;
        CountingWork refused;
        CHECK(executor.trySubmit(queued)); // fills the single queue slot
        CHECK(!executor.trySubmit(refused));

        gate.release.set();
        gate.done.wait();
        queued.done.wait();
        CHECK(queued.runs.load() == 1);
        CHECK(refused.runs.load() == 0);
        CHECK(!refused.done.isSet());
    }

    void testShutdownNowStillRunsAcceptedWork()
    {
        auto pool = std::make_unique<ThreadPool>(1, 8);
        const Executor executor = *pool;
        GateWork gate;
        CHECK(executor.trySubmit(gate));
        gate.started.wait();

        constexpr int kQueued = 5;
        CountingWork queued[kQueued];
        for (auto& work : queued)
        {
            CHECK(executor.trySubmit(work));
        }
        std::thread releaser(
            [&gate]
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                gate.release.set();
            }
        );
        pool->shutdown_now(); // queued works are either run by the worker or here, never dropped
        releaser.join();
        for (auto& work : queued)
        {
            CHECK(work.done.isSet());
            CHECK(work.runs.load() == 1);
        }
        pool.reset();
    }

    void testExternalAdapter()
    {
        SynchronousExecutor synchronous;
        const Executor executor = synchronous;
        CHECK(executor.concurrency() == 0);
        CountingWork work;
        CHECK(executor.trySubmit(work));
        CHECK(work.runs.load() == 1);
        CHECK(synchronous.submissions == 1);
    }

    void testSubmissionDoesNotAllocate()
    {
        ThreadPool pool(2, 256);
        const Executor executor = pool;
        constexpr int kWorks = 200;
        const auto works = std::make_unique<CountingWork[]>(kWorks);
        g_allocation_count.store(0);
        g_track_allocations.store(true);
        for (int i = 0; i < kWorks; ++i)
        {
            CHECK(executor.trySubmit(works[i]));
        }
        g_track_allocations.store(false);
        for (int i = 0; i < kWorks; ++i)
        {
            works[i].done.wait();
        }
        CHECK(g_allocation_count.load() == 0);
    }

    void testReuseAfterCompletion()
    {
        ThreadPool pool(2, 4);
        const Executor executor = pool;
        CountingWork work;
        for (int round = 0; round < 100; ++round)
        {
            work.done.clear();
            executor.execute(work);
            work.done.wait();
        }
        CHECK(work.runs.load() == 100);
    }
}

int main()
{
    struct Case
    {
        const char* name;
        void (*run)();
    };
    const Case cases[] = {
        {"empty executor", testEmptyExecutor},
        {"thread pool", testThreadPool},
        {"refused work untouched", testRefusedWorkIsUntouched},
        {"shutdown_now runs accepted work", testShutdownNowStillRunsAcceptedWork},
        {"external adapter", testExternalAdapter},
        {"submission does not allocate", testSubmissionDoesNotAllocate},
        {"reuse after completion", testReuseAfterCompletion},
    };
    for (const auto& item : cases)
    {
        std::printf("RUN %s\n", item.name);
        item.run();
        std::printf("PASS %s\n", item.name);
    }
    std::printf("%zu/%zu passed\n", std::size(cases), std::size(cases));
    return 0;
}
