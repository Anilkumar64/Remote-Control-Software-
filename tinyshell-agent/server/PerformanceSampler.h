#pragma once

#include "ExecutionEventBus.h"
#include "StructuredAuditLogger.h"
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>

namespace tsh {

enum class WorkloadClass {
  IDLE,
  CPU_BOUND,
  IO_BOUND,
  MEMORY_BOUND,
  NETWORK_BOUND
};

struct PerformanceSnapshot {
  float cpu_pct_avg = 0.0F;
  float mem_used_pct_avg = 0.0F;
  float iowait_pct_avg = 0.0F;
  int thread_count = 0;
  WorkloadClass workload = WorkloadClass::IDLE;
  std::chrono::system_clock::time_point sampled_at;
};

class PerformanceSampler {
public:
  PerformanceSampler() noexcept;
  ~PerformanceSampler() noexcept;

  PerformanceSampler(const PerformanceSampler &) = delete;
  PerformanceSampler &operator=(const PerformanceSampler &) = delete;
  PerformanceSampler(PerformanceSampler &&) = delete;
  PerformanceSampler &operator=(PerformanceSampler &&) = delete;

  void start(ExecutionEventBus *event_bus,
             StructuredAuditLogger *audit_logger) noexcept;
  void stop() noexcept;

  PerformanceSnapshot get_snapshot() const noexcept;
  std::vector<PerformanceSnapshot> recent_snapshots(std::size_t max) const;

private:
  struct Sample {
    float cpu_pct = 0.0F;
    float mem_used_pct = 0.0F;
    float iowait_pct = 0.0F;
    int thread_count = 0;
    std::chrono::system_clock::time_point sampled_at;
  };

  void loop() noexcept;
  bool collect_sample(Sample *sample) noexcept;
  bool accept_sample(const Sample &sample) noexcept;
  void add_sample_locked(const Sample &sample);
  PerformanceSnapshot snapshot_locked() const;
  void load_history() noexcept;
  void persist_history() const noexcept;
  void log(const std::string &detail) const noexcept;

  mutable std::shared_mutex mutex_;
  std::array<Sample, 6> rolling_{};
  std::size_t write_index_ = 0;
  std::size_t sample_count_ = 0;
  PerformanceSnapshot current_{};
  std::deque<PerformanceSnapshot> history_;

  std::atomic<bool> running_{false};
  std::thread thread_;
  ExecutionEventBus *event_bus_ = nullptr;
  StructuredAuditLogger *audit_logger_ = nullptr;
};

const char *workload_class_name(WorkloadClass workload) noexcept;

} // namespace tsh
