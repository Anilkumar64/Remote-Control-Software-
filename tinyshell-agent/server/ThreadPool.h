#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <utility>
#include <vector>

namespace tsh {

class ThreadPool {
public:
  explicit ThreadPool(std::size_t num_threads)
      : stop_(false), active_count_(0) {
    workers_.reserve(num_threads);
    for (std::size_t i = 0; i < num_threads; ++i) {
      workers_.emplace_back([this]() { worker_loop(); });
    }
  }

  bool submit(std::function<void()> task) {
    constexpr std::size_t kMaxPendingTasks = 10000;

    {
      std::lock_guard<std::mutex> lock(queue_mutex_);
      if (stop_.load(std::memory_order_acquire) ||
          task_queue_.size() >= kMaxPendingTasks) {
        return false;
      }
      task_queue_.push(std::move(task));
    }

    cv_.notify_one();
    return true;
  }

  void shutdown() {
    const bool was_stopped = stop_.exchange(true, std::memory_order_acq_rel);
    if (was_stopped) {
      return;
    }

    cv_.notify_all();
    for (auto &worker : workers_) {
      if (worker.joinable()) {
        worker.join();
      }
    }
  }

  std::size_t active_connections() const {
    return active_count_.load(std::memory_order_acquire);
  }

  ~ThreadPool() { shutdown(); }

private:
  void worker_loop() {
    while (true) {
      std::function<void()> task;
      {
        std::unique_lock<std::mutex> lock(queue_mutex_);
        cv_.wait(lock, [this]() {
          return stop_.load(std::memory_order_acquire) ||
                 !task_queue_.empty();
        });

        if (stop_.load(std::memory_order_acquire) && task_queue_.empty()) {
          return;
        }

        task = std::move(task_queue_.front());
        task_queue_.pop();
      }

      active_count_.fetch_add(1, std::memory_order_acq_rel);
      try {
        task();
      } catch (...) {
      }
      active_count_.fetch_sub(1, std::memory_order_acq_rel);
    }
  }

  std::vector<std::thread> workers_;
  std::queue<std::function<void()>> task_queue_;
  std::mutex queue_mutex_;
  std::condition_variable cv_;
  std::atomic<bool> stop_;
  std::atomic<std::size_t> active_count_;
};

} // namespace tsh
