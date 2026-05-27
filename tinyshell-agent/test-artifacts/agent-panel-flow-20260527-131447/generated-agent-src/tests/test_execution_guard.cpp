#include "server/ExecutionGuard.h"

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

bool starts_with(const std::string &text, const std::string &prefix) {
  return text.rfind(prefix, 0) == 0;
}

bool test_fast_task_returns_result() {
  const std::string result = tsh::ExecutionGuard::execute_with_timeout(
      std::chrono::milliseconds(1000), []() {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return std::string("ok");
      });
  return result == "ok";
}

bool test_slow_task_returns_timeout_message() {
  const std::string result = tsh::ExecutionGuard::execute_with_timeout(
      std::chrono::milliseconds(100), []() {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        return std::string("late");
      });
  return result.find("timed out") != std::string::npos;
}

bool test_throwing_task_returns_error_message() {
  const std::string result = tsh::ExecutionGuard::execute_with_timeout(
      std::chrono::milliseconds(1000), []() -> std::string {
        throw std::runtime_error("boom");
      });
  return starts_with(result, "Command error: ");
}

bool test_empty_string_is_valid_result() {
  const std::string result = tsh::ExecutionGuard::execute_with_timeout(
      std::chrono::milliseconds(1000), []() { return std::string(); });
  return result.empty();
}

bool test_zero_ms_task_returns_result() {
  const std::string result = tsh::ExecutionGuard::execute_with_timeout(
      std::chrono::milliseconds(1000), []() { return std::string("instant"); });
  return result == "instant";
}

bool test_multiple_concurrent_calls_return_results() {
  constexpr int kTaskCount = 10;
  std::atomic<int> ready{0};
  std::atomic<bool> start{false};
  std::vector<std::future<std::string>> futures;
  futures.reserve(kTaskCount);

  for (int i = 0; i < kTaskCount; ++i) {
    futures.push_back(std::async(std::launch::async, [&, i]() {
      ready.fetch_add(1);
      while (!start.load()) {
        std::this_thread::yield();
      }
      return tsh::ExecutionGuard::execute_with_timeout(
          std::chrono::milliseconds(1000),
          [i]() { return std::string("result-") + std::to_string(i); });
    }));
  }

  while (ready.load() != kTaskCount) {
    std::this_thread::yield();
  }
  start = true;

  for (int i = 0; i < kTaskCount; ++i) {
    const std::string expected = std::string("result-") + std::to_string(i);
    if (futures[static_cast<std::size_t>(i)].get() != expected) {
      return false;
    }
  }
  return true;
}

bool run_test(const std::string &name, bool (*test)()) {
  const bool passed = test();
  std::cout << (passed ? "PASS" : "FAIL") << " " << name << '\n';
  return passed;
}

} // namespace

int main() {
  bool all_passed = true;
  all_passed &= run_test("fast_task_returns_result", test_fast_task_returns_result);
  all_passed &=
      run_test("slow_task_returns_timeout_message", test_slow_task_returns_timeout_message);
  all_passed &=
      run_test("throwing_task_returns_error_message", test_throwing_task_returns_error_message);
  all_passed &= run_test("empty_string_is_valid_result",
                         test_empty_string_is_valid_result);
  all_passed &=
      run_test("zero_ms_task_returns_result", test_zero_ms_task_returns_result);
  all_passed &= run_test("multiple_concurrent_calls_return_results",
                         test_multiple_concurrent_calls_return_results);

  return all_passed ? 0 : 1;
}
