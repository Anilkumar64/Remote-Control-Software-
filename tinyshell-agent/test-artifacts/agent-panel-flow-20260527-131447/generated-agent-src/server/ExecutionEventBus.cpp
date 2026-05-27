#include "ExecutionEventBus.h"

#include <algorithm>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace tsh {

void ExecutionEventBus::publish(ExecutionEvent event) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    event.sequence = next_sequence_.fetch_add(1, std::memory_order_relaxed) + 1;
    event.timestamp = std::chrono::system_clock::now();
    events_.push_back(std::move(event));
    while (events_.size() > kMaxEventBufferSize) {
      events_.pop_front();
      ++evictions_;
    }
  }
  cv_.notify_all();
}

std::vector<ExecutionEvent>
ExecutionEventBus::poll(uint64_t after_sequence,
                        std::chrono::milliseconds timeout) {
  std::unique_lock<std::mutex> lock(mutex_);
  const bool ready = cv_.wait_for(lock, timeout, [&] {
    return has_event_after_locked(after_sequence);
  });
  if (!ready) {
    return {};
  }
  return snapshot_since_locked(after_sequence, events_.size());
}

uint64_t ExecutionEventBus::latest_sequence() const {
  return next_sequence_.load(std::memory_order_relaxed);
}

std::vector<ExecutionEvent> ExecutionEventBus::snapshot() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return {events_.begin(), events_.end()};
}

std::vector<ExecutionEvent>
ExecutionEventBus::snapshot_since(uint64_t since_sequence,
                                  std::size_t limit) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return snapshot_since_locked(since_sequence, limit);
}

std::vector<ExecutionEvent> ExecutionEventBus::wait_snapshot_since(
    uint64_t since_sequence, std::size_t limit,
    std::chrono::milliseconds timeout) const {
  std::unique_lock<std::mutex> lock(mutex_);
  cv_.wait_for(lock, timeout,
               [&] { return has_event_after_locked(since_sequence); });
  return snapshot_since_locked(since_sequence, limit);
}

std::size_t ExecutionEventBus::size() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return events_.size();
}

std::uint64_t ExecutionEventBus::evictions() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return evictions_;
}

uint64_t ExecutionEventBus::oldest_sequence() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return events_.empty() ? next_sequence_.load(std::memory_order_relaxed)
                         : events_.front().sequence;
}

const char *ExecutionEventBus::type_name(ExecutionEventType type) {
  switch (type) {
  case ExecutionEventType::ClientConnected:
    return "client_connected";
  case ExecutionEventType::Authenticated:
    return "authenticated";
  case ExecutionEventType::ExecutionStarted:
    return "execution_started";
  case ExecutionEventType::ExecutionCompleted:
    return "execution_completed";
  case ExecutionEventType::SecurityViolation:
    return "security_violation";
  case ExecutionEventType::ClientDisconnected:
    return "client_disconnected";
  case ExecutionEventType::RequestReceived:
    return "request_received";
  case ExecutionEventType::AstParsed:
    return "ast_parsed";
  case ExecutionEventType::RbacPassed:
    return "rbac_passed";
  case ExecutionEventType::AllowlistPassed:
    return "allowlist_passed";
  case ExecutionEventType::TaintPassed:
    return "taint_passed";
  case ExecutionEventType::WorkerAssigned:
    return "worker_assigned";
  case ExecutionEventType::StdoutChunk:
    return "stdout";
  case ExecutionEventType::StderrChunk:
    return "stderr";
  case ExecutionEventType::ExecutionFailed:
    return "execution_failed";
  case ExecutionEventType::AdminAction:
    return "admin_action";
  }
  return "unknown";
}

std::string ExecutionEventBus::now_iso8601() {
  return format_timestamp(std::chrono::system_clock::now());
}

std::string ExecutionEventBus::format_timestamp(
    std::chrono::system_clock::time_point timestamp) {
  const auto time = std::chrono::system_clock::to_time_t(timestamp);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      timestamp.time_since_epoch()) %
                  1000;
  std::tm tm{};
  localtime_r(&time, &tm);
  std::ostringstream out;
  out << std::put_time(&tm, "%Y-%m-%dT%H:%M:%S") << '.' << std::setw(3)
      << std::setfill('0') << ms.count();
  return out.str();
}

std::vector<ExecutionEvent>
ExecutionEventBus::snapshot_since_locked(uint64_t since_sequence,
                                         std::size_t limit) const {
  std::vector<ExecutionEvent> out;
  out.reserve(std::min(limit, events_.size()));
  for (const auto &event : events_) {
    if (event.sequence > since_sequence) {
      out.push_back(event);
      if (out.size() >= limit) {
        break;
      }
    }
  }
  return out;
}

bool ExecutionEventBus::has_event_after_locked(uint64_t after_sequence) const {
  return std::any_of(events_.begin(), events_.end(),
                     [after_sequence](const ExecutionEvent &event) {
                       return event.sequence > after_sequence;
                     });
}

} // namespace tsh
