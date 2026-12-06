#pragma once
//
// A non-owning, type-erased handle to "something that runs work": lux::cxx::ThreadPool, a
// std::execution / stdexec scheduler (lux/cxx/execution/SchedulerExecutor.hpp), or any third-party
// pool adapted by specialising ExecutorTraits. Libraries take an `Executor` by value; callers pass
// their executor by reference or pointer and the conversion picks the adapter at compile time.
//
// Cost model: an Executor is three pointers. Submitting is one indirect call into the adapter,
// which is inlined into it; the work itself is an intrusive node owned by the submitter, so the
// handle never allocates. Dispatch from the node to its body is one more indirect call, with no
// virtual table.
//
// Contract
// - The submitter owns the Work. It keeps the object alive, and does not submit it again, until
//   execute() has returned; typically the body signals completion as its last action and the
//   owner waits for that signal before reusing or destroying it.
// - trySubmit() never blocks. false means nothing was queued and the caller still owns the work.
// - An executor that accepted a work executes it exactly once. If it can no longer run it on its
//   own threads (abrupt shutdown, a stopped scheduler) it executes it on the thread that drops it.
//
#include <concepts>
#include <cstddef>
#include <memory>

namespace lux::cxx
{
    /// One unit of work. Derive through WorkItem rather than directly.
    class Work
    {
    public:
        Work(const Work&) = delete;
        Work& operator=(const Work&) = delete;

        void execute() noexcept
        {
            execute_(this);
        }

    protected:
        using ExecuteFn = void (*)(Work*) noexcept;

        explicit constexpr Work(ExecuteFn execute) noexcept: execute_(execute)
        {
        }

        ~Work() = default;

    private:
        ExecuteFn execute_;
    };

    /// CRTP base: execute() calls `Derived::run() noexcept`. run() may be private when Derived
    /// befriends WorkItem<Derived>.
    template<typename Derived>
    class WorkItem : public Work
    {
    protected:
        constexpr WorkItem() noexcept: Work(&WorkItem::invoke)
        {
        }

        ~WorkItem() = default;

    private:
        static void invoke(Work* work) noexcept
        {
            auto* self = static_cast<Derived*>(work);
            static_assert(noexcept(self->run()), "WorkItem: Derived::run() must be noexcept");
            self->run();
        }
    };

    /**
     * Adaptation point, specialised outside this header for each executor type `T`:
     *
     *     template<> struct lux::cxx::ExecutorTraits<MyPool>
     *     {
     *         static bool trySubmit(MyPool&, Work&) noexcept;        // required
     *         static std::size_t concurrency(const MyPool&) noexcept; // optional, 0 = unknown
     *     };
     */
    template<typename T>
    struct ExecutorTraits;

    template<typename T>
    concept TaskExecutor = requires(T& executor, Work& work) {
        { ExecutorTraits<T>::trySubmit(executor, work) } noexcept -> std::same_as<bool>;
    };

    template<typename T>
    concept ExecutorWithConcurrency = TaskExecutor<T> && requires(const T& executor) {
        { ExecutorTraits<T>::concurrency(executor) } noexcept -> std::convertible_to<std::size_t>;
    };

    class Executor
    {
    public:
        /// No executor: trySubmit() refuses everything, execute() runs on the calling thread.
        constexpr Executor() noexcept = default;

        constexpr Executor(std::nullptr_t) noexcept
        {
        }

        template<TaskExecutor T>
        constexpr Executor(T& executor) noexcept:
            object_(std::addressof(executor)), try_submit_(&trySubmitOf<T>), concurrency_(&concurrencyOf<T>)
        {
        }

        /// A null pointer means no executor, as with the older `ThreadPool*` parameters.
        template<TaskExecutor T>
        constexpr Executor(T* executor) noexcept
        {
            if (executor != nullptr)
            {
                *this = Executor(*executor);
            }
        }

        /// Queues `work`. false: there is no executor or it refused (full, closed); nothing was
        /// queued and the caller still owns `work`.
        [[nodiscard]] bool trySubmit(Work& work) const noexcept
        {
            return try_submit_ != nullptr && try_submit_(object_, work);
        }

        /// Runs `work` on the executor, or on the calling thread when it is refused.
        void execute(Work& work) const noexcept
        {
            if (!trySubmit(work))
            {
                work.execute();
            }
        }

        /// How many works may run at the same time; 0 when unknown or without an executor.
        [[nodiscard]] std::size_t concurrency() const noexcept
        {
            return concurrency_ != nullptr ? concurrency_(object_) : 0;
        }

        /// true when an executor is attached.
        [[nodiscard]] explicit constexpr operator bool() const noexcept
        {
            return try_submit_ != nullptr;
        }

    private:
        using TrySubmitFn = bool (*)(void*, Work&) noexcept;
        using ConcurrencyFn = std::size_t (*)(const void*) noexcept;

        template<typename T>
        static bool trySubmitOf(void* object, Work& work) noexcept
        {
            return ExecutorTraits<T>::trySubmit(*static_cast<T*>(object), work);
        }

        template<typename T>
        static std::size_t concurrencyOf(const void* object) noexcept
        {
            if constexpr (ExecutorWithConcurrency<T>)
            {
                return static_cast<std::size_t>(ExecutorTraits<T>::concurrency(*static_cast<const T*>(object)));
            }
            else
            {
                return 0;
            }
        }

        void* object_{nullptr};
        TrySubmitFn try_submit_{nullptr};
        ConcurrencyFn concurrency_{nullptr};
    };
}
