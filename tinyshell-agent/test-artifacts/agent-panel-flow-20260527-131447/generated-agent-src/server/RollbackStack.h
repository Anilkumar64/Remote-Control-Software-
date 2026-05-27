#pragma once

#include "StructuredAuditLogger.h"
#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace tsh {

struct AgentConfigSnapshot {
  std::string snapshot_id;
  std::chrono::system_clock::time_point taken_at;
  int worker_count = 0;
  int cache_size_pct = 100;
  int exec_rate_pct = 100;
  std::string applied_mutation_id;
};

class RollbackStack {
public:
  explicit RollbackStack(StructuredAuditLogger *audit_logger = nullptr) noexcept;
  ~RollbackStack() noexcept;

  RollbackStack(const RollbackStack &) = delete;
  RollbackStack &operator=(const RollbackStack &) = delete;

  void set_audit_logger(StructuredAuditLogger *audit_logger) noexcept;
  void push(const AgentConfigSnapshot &snapshot) noexcept;
  std::optional<AgentConfigSnapshot> pop() noexcept;
  void restore_safe_defaults() noexcept;

private:
  void load() noexcept;
  void persist_locked() const noexcept;
  void log(const std::string &detail, const std::string &result) const noexcept;

  mutable std::mutex mutex_;
  std::vector<AgentConfigSnapshot> stack_;
  StructuredAuditLogger *audit_logger_ = nullptr;
};

} // namespace tsh
