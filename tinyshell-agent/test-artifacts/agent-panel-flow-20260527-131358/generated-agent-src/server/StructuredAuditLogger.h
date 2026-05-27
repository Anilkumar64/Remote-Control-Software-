#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace tsh {

class StructuredAuditLogger {
public:
  explicit StructuredAuditLogger(const std::string &log_path);

  void log_event(const std::string &user, const std::string &action,
                 const std::string &resource, const std::string &result);

  void flush_and_close();

  std::vector<std::string> read_recent(int max_lines) const;

private:
  void rotate_if_needed_locked(); // FIX: prevent unbounded audit log growth.
  static std::string escape_json(const std::string &value);
  static std::string current_timestamp();

  std::string log_path_;
  mutable std::mutex write_mutex_;
  std::atomic<bool> closed_{false};
};

} // namespace tsh
