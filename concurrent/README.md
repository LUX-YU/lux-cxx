# Concurrent Module

Concurrent programming infrastructure and utilities (under development).

## Overview

The Concurrent module will provide thread-safe data structures, synchronization primitives, and parallel algorithms optimized for high-performance applications.

## Planned Features

- **Lock-Free Data Structures**: Queue, stack, hash table implementations
- **Thread Pool**: Configurable thread pool with work stealing
- **Atomic Operations**: High-level atomic operation wrappers
- **Memory Ordering**: Utilities for memory ordering and barriers
- **Parallel Algorithms**: STL-style parallel algorithm implementations

## Executor: injecting parallelism into libraries

`lux/cxx/concurrent/Executor.hpp` lets a library accept "something that runs work" without
depending on a particular pool. The library takes a `lux::cxx::Executor` by value: a non-owning
handle of three pointers, empty by default (= run on the calling thread). Callers pass their
executor by reference or pointer:

```cpp
lux::cxx::ThreadPool pool{8};
reader.open(path, pool);                 // ThreadPool& or ThreadPool* (nullptr = empty)

exec::static_thread_pool stdexec_pool{8};
auto scheduler = stdexec_pool.get_scheduler();
reader.open(path, scheduler);            // needs lux/cxx/execution/SchedulerExecutor.hpp
```

Work is an intrusive node owned by the submitter, so submitting never allocates:

```cpp
class DecodeJob : public lux::cxx::WorkItem<DecodeJob>
{
public:
    lux::cxx::CompletionFlag done;
    void run() noexcept { /* ... */ done.set(); }   // set() is the last access
};

DecodeJob job;
if (!executor.trySubmit(job))   // never blocks; false = refused, nothing queued
    job.execute();              // or skip, for speculative work
job.done.wait();                // before reusing or destroying the job
```

Contract: the submitter keeps the work alive until it has run; an executor that accepted a work
runs it exactly once (`ThreadPool::shutdown_now()` and stopped schedulers run it on the discarding
thread rather than dropping it). Other pools are adapted from outside by specialising
`lux::cxx::ExecutorTraits<T>` with `static bool trySubmit(T&, Work&) noexcept` and, optionally,
`static std::size_t concurrency(const T&) noexcept`.

Cost (MSVC, `executor_benchmark`): submit + run through `Executor` adds about 0.8 ns over a direct
call on the concrete type; a `std::function`-based erasure costs 12-40 ns per task. End to end on a
`ThreadPool` the queue dominates and both paths measure the same.

## Status

This module is currently under development. Check back for updates.

## Building

```cmake
target_link_libraries(your_target PRIVATE lux::cxx::concurrent)
```

## Dependencies

- **C++ Standard**: C++20 or later
- **Standard Library**: `<atomic>`, `<thread>`, `<mutex>`
- **Platform**: Threading support required