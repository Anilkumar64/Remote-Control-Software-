#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace tsh {

constexpr std::size_t kMaxEventBufferSize = 10000;

enum class ExecutionEventType {
  ClientConnected,
  Authenticated,
  ExecutionStarted,
  ExecutionCompleted,
  SecurityViolation,
  ClientDisconnected,
  RequestReceived,
  AstParsed,
  RbacPassed,
  AllowlistPassed,
  TaintPassed,
  WorkerAssigned,
  StdoutChunk,
  StderrChunk,
  ExecutionFailed,
  AdminAction
};

struct ExecutionEvent {
  ExecutionEventType type = ExecutionEventType::ClientConnected;
  std::string user;
  std::string client_ip;
  std::string command;
  std::string worker;
  std::string state;
  std::string detail;
  std::string result;
  std::string request_id;
  int64_t duration_ms = 0;
  uint64_t sequence = 0;
  std::chrono::system_clock::time_point timestamp;

  // Kept for the existing dashboard/API code in this repository.
  std::string tenant;
};

class ExecutionEventBus {
public:
  void publish(ExecutionEvent event);
  std::vector<ExecutionEvent> poll(uint64_t after_sequence,
                                   std::chrono::milliseconds timeout);
  uint64_t latest_sequence() const;

  std::vector<ExecutionEvent> snapshot() const;
  std::vector<ExecutionEvent> snapshot_since(uint64_t since_sequence,
                                             std::size_t limit) const;
  std::vector<ExecutionEvent>
  wait_snapshot_since(uint64_t since_sequence, std::size_t limit,
                      std::chrono::milliseconds timeout) const;
  std::size_t size() const;
  std::uint64_t evictions() const;
  uint64_t oldest_sequence() const;

  static const char *type_name(ExecutionEventType type);
  static std::string now_iso8601();
  static std::string format_timestamp(
      std::chrono::system_clock::time_point timestamp);

private:
  std::vector<ExecutionEvent> snapshot_since_locked(uint64_t since_sequence,
                                                    std::size_t limit) const;
  bool has_event_after_locked(uint64_t after_sequence) const;

  mutable std::mutex mutex_;
  mutable std::condition_variable cv_;
  std::deque<ExecutionEvent> events_;
  std::atomic<uint64_t> next_sequence_{0};
  std::uint64_t evictions_ = 0;
};

} // namespace tsh
