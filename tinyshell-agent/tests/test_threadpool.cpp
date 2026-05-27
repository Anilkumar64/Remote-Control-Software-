#include "server/ThreadPool.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

template <typename Predicate>
bool wait_until(Predicate predicate, std::chrono::milliseconds timeout) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (predicate()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return predicate();
}

bool test_executes_100_submitted_tasks() {
  tsh::ThreadPool pool(4);
  std::atomic<int> counter{0};

  for (int i = 0; i < 100; ++i) {
    if (!pool.submit([&counter]() { counter.fetch_add(1); })) {
      return false;
    }
  }

  pool.shutdown();
  return counter.load() == 100;
}

bool test_submit_returns_false_after_shutdown() {
  tsh::ThreadPool pool(2);
  pool.shutdown();
  return !pool.submit([]() {});
}

bool test_submit_returns_false_when_queue_exceeds_10000_tasks() {
  tsh::ThreadPool pool(1);
  std::atomic<bool> release_worker{false};

  if (!pool.submit([&release_worker]() {
        while (!release_worker.load()) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      })) {
    return false;
  }

  if (!wait_until([&pool]() { return pool.active_connections() == 1U; },
                  std::chrono::seconds(2))) {
    release_worker = true;
    pool.shutdown();
    return false;
  }

  for (std::size_t i = 0; i < 10000U; ++i) {
    if (!pool.submit([]() {})) {
      release_worker = true;
      pool.shutdown();
      return false;
    }
  }

  const bool rejected = !pool.submit([]() {});
  release_worker = true;
  pool.shutdown();
  return rejected;
}

bool test_active_connections_counts_executing_tasks() {
  constexpr std::size_t kTaskCount = 4;
  tsh::ThreadPool pool(kTaskCount);
  std::atomic<bool> release_tasks{false};

  for (std::size_t i = 0; i < kTaskCount; ++i) {
    if (!pool.submit([&release_tasks]() {
          while (!release_tasks.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
        })) {
      release_tasks = true;
      pool.shutdown();
      return false;
    }
  }

  const bool counted =
      wait_until([&pool]() { return pool.active_connections() == kTaskCount; },
                 std::chrono::seconds(2)) &&
      pool.active_connections() == kTaskCount;

  release_tasks = true;
  pool.shutdown();
  return counted;
}

bool test_shutdown_blocks_until_in_progress_tasks_complete() {
  tsh::ThreadPool pool(1);
  std::atomic<int> counter{0};

  if (!pool.submit([&counter]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        counter.fetch_add(1);
      })) {
    return false;
  }

  pool.shutdown();
  return counter.load() == 1;
}

bool test_destructor_calls_shutdown_safely() {
  std::atomic<int> counter{0};
  {
    tsh::ThreadPool pool(2);
    for (int i = 0; i < 20; ++i) {
      if (!pool.submit([&counter]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            counter.fetch_add(1);
          })) {
        return false;
      }
    }
  }

  return counter.load() == 20;
}

bool test_thread_safety_with_simultaneous_submitters() {
  constexpr int kSubmitterCount = 8;
  constexpr int kTasksPerSubmitter = 250;

  tsh::ThreadPool pool(4);
  std::atomic<bool> start{false};
  std::atomic<int> ready{0};
  std::atomic<int> accepted{0};
  std::atomic<int> completed{0};
  std::vector<std::thread> submitters;
  submitters.reserve(kSubmitterCount);

  for (int i = 0; i < kSubmitterCount; ++i) {
    submitters.emplace_back([&]() {
      ready.fetch_add(1);
      while (!start.load()) {
        std::this_thread::yield();
      }
      for (int task = 0; task < kTasksPerSubmitter; ++task) {
        if (pool.submit([&completed]() { completed.fetch_add(1); })) {
          accepted.fetch_add(1);
        }
      }
    });
  }

  if (!wait_until([&ready]() { return ready.load() == kSubmitterCount; },
                  std::chrono::seconds(2))) {
    start = true;
    for (auto &thread : submitters) {
      thread.join();
    }
    pool.shutdown();
    return false;
  }

  start = true;
  for (auto &thread : submitters) {
    thread.join();
  }

  pool.shutdown();
  return accepted.load() == kSubmitterCount * kTasksPerSubmitter &&
         completed.load() == accepted.load();
}

bool run_test(const std::string &name, bool (*test)()) {
  const bool passed = test();
  std::cout << (passed ? "PASS" : "FAIL") << " " << name << '\n';
  return passed;
}

} // namespace

int main() {
  bool all_passed = true;
  all_passed &=
      run_test("executes_100_submitted_tasks", test_executes_100_submitted_tasks);
  all_passed &= run_test("submit_returns_false_after_shutdown",
                         test_submit_returns_false_after_shutdown);
  all_passed &= run_test("submit_returns_false_when_queue_exceeds_10000_tasks",
                         test_submit_returns_false_when_queue_exceeds_10000_tasks);
  all_passed &= run_test("active_connections_counts_executing_tasks",
                         test_active_connections_counts_executing_tasks);
  all_passed &= run_test("shutdown_blocks_until_in_progress_tasks_complete",
                         test_shutdown_blocks_until_in_progress_tasks_complete);
  all_passed &= run_test("destructor_calls_shutdown_safely",
                         test_destructor_calls_shutdown_safely);
  all_passed &= run_test("thread_safety_with_simultaneous_submitters",
                         test_thread_safety_with_simultaneous_submitters);

  return all_passed ? 0 : 1;
}
