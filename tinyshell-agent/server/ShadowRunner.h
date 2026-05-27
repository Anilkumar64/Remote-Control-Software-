#pragma once

#include "PerformanceSampler.h"
#include "RollbackStack.h"
#include "StructuredAuditLogger.h"
#include <atomic>
#include <chrono>
#include <functional> // FIX: completion/drop callbacks report async mutation outcomes to enrollment.
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tsh {

struct PendingMutation {
  std::string mutation_id;
  std::string rule_id;
  std::string action;
  float delta = 0.0F;
  std::chrono::system_clock::time_point created_at;
  bool controller_signed = false;
  std::vector<uint8_t> signature;
};

struct MutationRuntimeStatus {
  std::string state = "idle";
  std::string current_mutation_id;
  std::string rule_id;
  std::string action;
  int elapsed_seconds = 0;
  int window_seconds = 60;
  float perf_delta_pct = 0.0F;
};

class ShadowRunner {
public:
  ShadowRunner() noexcept = default;
  ~ShadowRunner() noexcept;

  ShadowRunner(const ShadowRunner &) = delete;
  ShadowRunner &operator=(const ShadowRunner &) = delete;

  void configure(RollbackStack *rollback_stack,
                 StructuredAuditLogger *audit_logger) noexcept;
  void set_completion_callback( // FIX: MutationGene needs the final shadow-window decision.
      std::function<void(const PendingMutation &, bool)> callback) noexcept; // FIX: accepted bool maps to accepted/rolled_back sync history.
  void set_drop_callback( // FIX: busy drops must become controller-visible mutation history.
      std::function<void(const PendingMutation &, const std::string &)> callback) noexcept; // FIX: carries the drop reason without changing PendingMutation.
  void submit(const PendingMutation &mutation,
              PerformanceSampler *sampler) noexcept;
  void stop() noexcept;
  MutationRuntimeStatus status() const noexcept;

private:
  void run_window(PendingMutation mutation, PerformanceSampler *sampler) noexcept;
  static float target_metric(const PerformanceSnapshot &snapshot,
                             const std::string &action) noexcept;
  static bool improvement_is_better(const std::string &action) noexcept;
  static bool correctness_ok(const PerformanceSnapshot &before,
                             const PerformanceSnapshot &after,
                             const std::string &action) noexcept;
  void set_status(const MutationRuntimeStatus &status) noexcept;
  void log(const std::string &action, const std::string &detail,
           const std::string &result) const noexcept;

  mutable std::mutex mutex_;
  MutationRuntimeStatus status_;
  std::thread worker_;
  std::atomic<bool> running_{false};
  RollbackStack *rollback_stack_ = nullptr;
  StructuredAuditLogger *audit_logger_ = nullptr;
  std::function<void(const PendingMutation &, bool)> on_complete_; // FIX: records accepted/rolled_back after run_window finishes.
  std::function<void(const PendingMutation &, const std::string &)> on_drop_; // FIX: records dropped_busy when submit cannot start.
};

} // namespace tsh
