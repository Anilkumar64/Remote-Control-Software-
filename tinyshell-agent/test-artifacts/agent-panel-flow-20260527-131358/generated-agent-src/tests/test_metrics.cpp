#include "server/Metrics.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

bool nearly_equal(double lhs, double rhs) {
  return std::fabs(lhs - rhs) < 0.000001;
}

bool test_active_connections_starts_at_zero_increments_and_decrements() {
  tsh::Metrics metrics;
  if (metrics.active_connections() != 0) {
    return false;
  }
  metrics.connection_opened();
  metrics.connection_opened();
  if (metrics.active_connections() != 2) {
    return false;
  }
  metrics.connection_closed();
  return metrics.active_connections() == 1;
}

bool test_active_connections_never_goes_below_zero() {
  tsh::Metrics metrics;
  metrics.connection_closed();
  metrics.connection_closed();
  return metrics.active_connections() == 0;
}

bool test_total_connections_counts_all_opens_after_closes() {
  tsh::Metrics metrics;
  metrics.connection_opened();
  metrics.connection_closed();
  metrics.connection_opened();
  metrics.connection_closed();
  return metrics.total_connections() == 2 && metrics.active_connections() == 0;
}

bool test_record_command_increments_success_or_failure_counter() {
  tsh::Metrics metrics;
  metrics.record_command(true, std::chrono::milliseconds(10));
  metrics.record_command(false, std::chrono::milliseconds(20));
  metrics.record_command(true, std::chrono::milliseconds(30));
  return metrics.total_commands() == 3 && metrics.successful_commands() == 2 &&
         metrics.failed_commands() == 1;
}

bool test_average_command_duration_ms_across_multiple_recordings() {
  tsh::Metrics metrics;
  metrics.record_command(true, std::chrono::milliseconds(10));
  metrics.record_command(false, std::chrono::milliseconds(20));
  metrics.record_command(true, std::chrono::milliseconds(30));
  return nearly_equal(metrics.average_command_duration_ms(), 20.0);
}

bool test_average_command_duration_ms_returns_zero_with_no_recordings() {
  tsh::Metrics metrics;
  return nearly_equal(metrics.average_command_duration_ms(), 0.0);
}

bool test_prometheus_format_contains_required_metric_names() {
  tsh::Metrics metrics;
  metrics.connection_opened();
  metrics.record_command(true, std::chrono::milliseconds(25));
  metrics.record_command(false, std::chrono::milliseconds(75));
  const std::string output = metrics.prometheus_format();

  return output.find("tsh_active_connections") != std::string::npos &&
         output.find("tsh_total_connections_total") != std::string::npos &&
         output.find("tsh_commands_total{status=\"success\"}") !=
             std::string::npos &&
         output.find("tsh_commands_total{status=\"failure\"}") !=
             std::string::npos &&
         output.find("tsh_command_duration_ms_avg") != std::string::npos;
}

bool test_thread_safety_final_counts_are_correct() {
  constexpr int kThreadCount = 50;
  constexpr int kIterationsPerThread = 100;
  tsh::Metrics metrics;
  std::atomic<int> ready{0};
  std::atomic<bool> start{false};
  std::vector<std::thread> threads;
  threads.reserve(kThreadCount);

  for (int thread_index = 0; thread_index < kThreadCount; ++thread_index) {
    threads.emplace_back([thread_index, &metrics, &ready, &start]() {
      ready.fetch_add(1);
      while (!start.load()) {
        std::this_thread::yield();
      }
      for (int iteration = 0; iteration < kIterationsPerThread; ++iteration) {
        metrics.connection_opened();
        metrics.record_command((thread_index + iteration) % 2 == 0,
                               std::chrono::milliseconds(5));
        metrics.connection_closed();
      }
    });
  }

  while (ready.load() != kThreadCount) {
    std::this_thread::yield();
  }
  start = true;
  for (auto &thread : threads) {
    thread.join();
  }

  const std::int64_t expected_total =
      static_cast<std::int64_t>(kThreadCount * kIterationsPerThread);
  return metrics.active_connections() == 0 &&
         metrics.total_connections() == expected_total &&
         metrics.total_commands() == expected_total &&
         metrics.successful_commands() + metrics.failed_commands() ==
             expected_total &&
         nearly_equal(metrics.average_command_duration_ms(), 5.0);
}

bool run_test(const std::string &name, bool (*test)()) {
  const bool passed = test();
  std::cout << (passed ? "PASS" : "FAIL") << ' ' << name << '\n';
  return passed;
}

} // namespace

int main() {
  bool all_passed = true;
  all_passed &= run_test(
      "active_connections_starts_at_zero_increments_and_decrements",
      test_active_connections_starts_at_zero_increments_and_decrements);
  all_passed &= run_test("active_connections_never_goes_below_zero",
                         test_active_connections_never_goes_below_zero);
  all_passed &= run_test("total_connections_counts_all_opens_after_closes",
                         test_total_connections_counts_all_opens_after_closes);
  all_passed &= run_test("record_command_increments_success_or_failure_counter",
                         test_record_command_increments_success_or_failure_counter);
  all_passed &= run_test(
      "average_command_duration_ms_across_multiple_recordings",
      test_average_command_duration_ms_across_multiple_recordings);
  all_passed &= run_test(
      "average_command_duration_ms_returns_zero_with_no_recordings",
      test_average_command_duration_ms_returns_zero_with_no_recordings);
  all_passed &= run_test("prometheus_format_contains_required_metric_names",
                         test_prometheus_format_contains_required_metric_names);
  all_passed &= run_test("thread_safety_final_counts_are_correct",
                         test_thread_safety_final_counts_are_correct);

  return all_passed ? 0 : 1;
}
