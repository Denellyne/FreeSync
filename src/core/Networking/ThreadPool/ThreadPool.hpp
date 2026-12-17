#pragma once
#include "../../FSQueue/FSQueue.hpp"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <unistd.h>
#include <vector>

static inline unsigned maxThreads() noexcept {
  return std::thread::hardware_concurrency();
}

using Job = std::function<void()>;

class ThreadPool {
public:
  ThreadPool() = delete;
  ThreadPool(const ThreadPool &) = delete;
  ThreadPool &operator=(const ThreadPool &) = delete;

  constexpr static inline ThreadPool &getPool() noexcept {
    static ThreadPool pool(maxThreads());
    return pool;
  }
  explicit ThreadPool(const size_t threadCount) noexcept {
    // std::println("Starting ThreadPool with {} threads", threadCount);
    this->_workers.reserve(threadCount);
    for (size_t i = 0; i < threadCount; i++) {
      this->_workers.emplace_back([this] {
        while (true) {
          Job task;
          {
            std::unique_lock<std::mutex> lock(this->_mutex);

            this->_cv.wait(lock, [this] {
              return !this->_tasks.emptyUnsafe() || this->_terminate;
            });

            if (this->_terminate && this->_tasks.emptyUnsafe()) {
              // std::println("Thread {} is shutting down", i);
              return;
            }

            task = this->_tasks.popUnsafe();
          }

          // try {
          //   std::println("Thread {} is executing a job", i);
          task(); // Given we compile with -fno-exceptions this should never
                  // throw
          // } catch (const std::exception &e) {
          //   std::println("Caught exception {}", e.what());
          // }
        }
      });
    }
  }
  ~ThreadPool() noexcept {
    // std::println("Shutting down ThreadPool");
    this->shutdown();
  }

  void enqueue(Job &&task) noexcept {
    {
      std::unique_lock<std::mutex> lock(this->_mutex);
      this->_tasks.enqueueUnsafe(std::move(task));
    }
    this->_cv.notify_one();
  }

  void shutdown() noexcept {
    this->_terminate.store(true);
    this->_cv.notify_all();

    for (auto &th : this->_workers)
      if (th.joinable())
        th.join();
  }

private:
  FSQueue<Job> _tasks;
  std::vector<std::thread> _workers;
  std::condition_variable _cv;
  std::mutex _mutex;
  std::atomic_bool _terminate = false;
};
