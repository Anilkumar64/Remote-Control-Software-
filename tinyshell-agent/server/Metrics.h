#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <mutex>
#include <string>
#include <unordered_map>

namespace tsh {

class Metrics {
public:
  void connection_opened();
  void connection_closed();
  void record_command(bool success, std::chrono::milliseconds duration);

  int active_connections() const;
  std::int64_t total_connections() const;
  std::int64_t total_commands() const;
  std::int64_t successful_commands() const;
  std::int64_t failed_commands() const;
  double average_command_duration_ms() const;
  std::string prometheus_format() const;

  std::uint64_t ok_count() const;
  std::uint64_t error_count() const;
  std::uint64_t requests_total() const;
  void increment_auth_failure(const std::string &ip);
  std::string prometheus(std::size_t queue_depth) const;

private:
  std::atomic<int> active_connections_{0};
  std::atomic<std::int64_t> total_connections_{0};
  std::atomic<std::int64_t> successful_commands_{0};
  std::atomic<std::int64_t> failed_commands_{0};
  std::atomic<std::int64_t> total_duration_ms_{0};

  mutable std::mutex auth_mutex_;
  std::unordered_map<std::string, std::uint64_t> auth_failures_by_ip_;
};

} // namespace tsh
