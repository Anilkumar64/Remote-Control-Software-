#include "Metrics.h"

#include <sstream>

namespace tsh {

void Metrics::connection_opened() {
  active_connections_.fetch_add(1, std::memory_order_relaxed);
  total_connections_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::connection_closed() {
  int current = active_connections_.load(std::memory_order_relaxed);
  while (current > 0 &&
         !active_connections_.compare_exchange_weak(
             current, current - 1, std::memory_order_relaxed,
             std::memory_order_relaxed)) {
  }
}

void Metrics::record_command(bool success,
                             std::chrono::milliseconds duration) {
  if (success) {
    successful_commands_.fetch_add(1, std::memory_order_relaxed);
  } else {
    failed_commands_.fetch_add(1, std::memory_order_relaxed);
  }
  total_duration_ms_.fetch_add(duration.count(), std::memory_order_relaxed);
}

int Metrics::active_connections() const {
  return active_connections_.load(std::memory_order_relaxed);
}

std::int64_t Metrics::total_connections() const {
  return total_connections_.load(std::memory_order_relaxed);
}

std::int64_t Metrics::total_commands() const {
  return successful_commands_.load(std::memory_order_relaxed) +
         failed_commands_.load(std::memory_order_relaxed);
}

std::int64_t Metrics::successful_commands() const {
  return successful_commands_.load(std::memory_order_relaxed);
}

std::int64_t Metrics::failed_commands() const {
  return failed_commands_.load(std::memory_order_relaxed);
}

double Metrics::average_command_duration_ms() const {
  const std::int64_t commands = total_commands();
  if (commands == 0) {
    return 0.0;
  }
  return static_cast<double>(
             total_duration_ms_.load(std::memory_order_relaxed)) /
         static_cast<double>(commands);
}

std::string Metrics::prometheus_format() const {
  std::ostringstream out;
  out << "# TYPE tsh_active_connections gauge\n";
  out << "tsh_active_connections " << active_connections() << '\n';
  out << "# TYPE tsh_total_connections_total counter\n";
  out << "tsh_total_connections_total " << total_connections() << '\n';
  out << "# TYPE tsh_commands_total counter\n";
  out << "tsh_commands_total{status=\"success\"} " << successful_commands()
      << '\n';
  out << "tsh_commands_total{status=\"failure\"} " << failed_commands()
      << '\n';
  out << "# TYPE tsh_command_duration_ms_avg gauge\n";
  out << "tsh_command_duration_ms_avg " << average_command_duration_ms()
      << '\n';
  return out.str();
}

std::uint64_t Metrics::ok_count() const {
  return static_cast<std::uint64_t>(successful_commands());
}

std::uint64_t Metrics::error_count() const {
  return static_cast<std::uint64_t>(failed_commands());
}

std::uint64_t Metrics::requests_total() const {
  return static_cast<std::uint64_t>(total_connections());
}

void Metrics::increment_auth_failure(const std::string &ip) {
  std::lock_guard<std::mutex> lock(auth_mutex_);
  ++auth_failures_by_ip_[ip];
}

std::string Metrics::prometheus(std::size_t queue_depth) const {
  std::ostringstream out;
  out << prometheus_format();
  out << "tsh_scheduler_queue_depth " << queue_depth << '\n';

  std::lock_guard<std::mutex> lock(auth_mutex_);
  for (const auto &entry : auth_failures_by_ip_) {
    out << "auth_failures_total{ip=\"" << entry.first << "\"} "
        << entry.second << '\n';
  }
  return out.str();
}

} // namespace tsh
