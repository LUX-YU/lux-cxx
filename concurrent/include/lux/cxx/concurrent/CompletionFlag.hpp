#pragma once
//
// One-shot "this work has finished" flag for owner-held Work objects (see Executor.hpp).
//
// The body calls set() as its last action; the owner calls wait() and may destroy the work, or
// clear() and submit it again, as soon as wait() returns. set() notifies while holding the mutex
// and touches nothing after unlocking it, which the standard guarantees is safe even when the
// waiter destroys the flag immediately ([thread.mutex.class]). An atomic wait/notify pair would
// not be: notify() would run on an object the owner may already have freed.
//
#include <condition_variable>
#include <mutex>

namespace lux::cxx
{
    class CompletionFlag
    {
    public:
        CompletionFlag() noexcept = default;
        CompletionFlag(const CompletionFlag&) = delete;
        CompletionFlag& operator=(const CompletionFlag&) = delete;

        /// Marks the work finished and wakes waiters. Last action of the work's body.
        void set() noexcept
        {
            std::lock_guard lock(mutex_);
            is_set_ = true;
            changed_.notify_all();
        }

        /// Blocks until set(). Everything the body wrote before set() is visible afterwards.
        void wait() noexcept
        {
            std::unique_lock lock(mutex_);
            changed_.wait(
                lock,
                [this]
                {
                    return is_set_;
                }
            );
        }

        [[nodiscard]] bool isSet() noexcept
        {
            std::lock_guard lock(mutex_);
            return is_set_;
        }

        /// Re-arms the flag. Only while no submission of the work is in flight.
        void clear() noexcept
        {
            std::lock_guard lock(mutex_);
            is_set_ = false;
        }

    private:
        std::mutex mutex_;
        std::condition_variable changed_;
        bool is_set_{false};
    };
}
