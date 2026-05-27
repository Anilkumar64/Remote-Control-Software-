#include "ShadowRunner.h"

#include "AgentIdentity.h"
#include "../config/tsh_config.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <utility> // FIX: move callbacks into ShadowRunner storage.

namespace tsh {

ShadowRunner::~ShadowRunner() noexcept { stop(); }

void ShadowRunner::configure(RollbackStack *rollback_stack,
                             StructuredAuditLogger *audit_logger) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  rollback_stack_ = rollback_stack;
  audit_logger_ = audit_logger;
}

void ShadowRunner::set_completion_callback( // FIX: expose final async mutation outcome to MutationGene.
    std::function<void(const PendingMutation &, bool)> callback) noexcept { // FIX: callback shape matches accepted/rolled_back decision.
  std::lock_guard<std::mutex> lock(mutex_); // FIX: protect callback replacement against worker access.
  on_complete_ = std::move(callback); // FIX: store completion sink owned by MutationGene.
}

void ShadowRunner::set_drop_callback( // FIX: expose shadow_busy drops to MutationGene/enrollment.
    std::function<void(const PendingMutation &, const std::string &)> callback) noexcept { // FIX: preserve the drop reason for sync history.
  std::lock_guard<std::mutex> lock(mutex_); // FIX: protect callback replacement against submit calls.
  on_drop_ = std::move(callback); // FIX: store drop sink owned by MutationGene.
}

void ShadowRunner::submit(const PendingMutation &mutation,
                          PerformanceSampler *sampler) noexcept {
  std::unique_lock<std::mutex> lock(mutex_);
  if (running_.load()) {
    auto on_drop = on_drop_; // FIX: copy callback before unlocking to avoid deadlock.
    lock.unlock();
    log("mutate_rejected", mutation.mutation_id, "shadow_busy");
    if (on_drop) // FIX: report busy drop into enrollment pending sync.
      on_drop(mutation, "dropped_busy"); // FIX: controller must see dropped mutation attempts.
    return;
  }
  if (worker_.joinable()) {
    std::thread old_worker = std::move(worker_);
    lock.unlock();
    old_worker.join();
    lock.lock();
    if (running_.load()) {
      auto on_drop = on_drop_; // FIX: copy callback before unlocking to avoid deadlock.
      lock.unlock();
      log("mutate_rejected", mutation.mutation_id, "shadow_busy");
      if (on_drop) // FIX: report busy drop after joined-worker race.
        on_drop(mutation, "dropped_busy"); // FIX: avoid silent mutation loss.
      return;
    }
  }
  running_.store(true);
  worker_ = std::thread([this, mutation, sampler]() { run_window(mutation, sampler); });
}

void ShadowRunner::stop() noexcept {
  running_.store(false);
  if (worker_.joinable())
    worker_.join();
}

MutationRuntimeStatus ShadowRunner::status() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return status_;
}

void ShadowRunner::run_window(PendingMutation mutation,
                              PerformanceSampler *sampler) noexcept {
  bool accepted = false; // FIX: remember final decision for completion callback.
  try {
    const int window_seconds =
        Config::read_int("TSH_SHADOW_WINDOW_SEC", 60, 10, 300);
    const auto start = std::chrono::steady_clock::now();
    const PerformanceSnapshot before =
        sampler ? sampler->get_snapshot() : PerformanceSnapshot{};
    const float before_metric = target_metric(before, mutation.action);
    MutationRuntimeStatus st;
    st.state = "shadow_running";
    st.current_mutation_id = mutation.mutation_id;
    st.rule_id = mutation.rule_id;
    st.action = mutation.action;
    st.window_seconds = window_seconds;
    set_status(st);

    while (running_.load()) {
      const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::steady_clock::now() - start)
                               .count();
      PerformanceSnapshot now = sampler ? sampler->get_snapshot() : before;
      const float after_metric = target_metric(now, mutation.action);
      const float delta = before_metric <= 0.01F
                              ? 0.0F
                              : ((before_metric - after_metric) / before_metric) *
                                    100.0F;
      st.elapsed_seconds = static_cast<int>(elapsed);
      st.perf_delta_pct =
          improvement_is_better(mutation.action) ? delta : -delta;
      set_status(st);
      if (elapsed >= window_seconds)
        break;
      std::this_thread::sleep_for(std::chrono::seconds(1));
    }

    const PerformanceSnapshot after =
        sampler ? sampler->get_snapshot() : PerformanceSnapshot{};
    const float after_metric = target_metric(after, mutation.action);
    const float improvement =
        before_metric <= 0.01F
            ? 0.0F
            : ((before_metric - after_metric) / before_metric) * 100.0F;
	    const bool correctness = correctness_ok(before, after, mutation.action);
	    if (running_.load() && correctness && improvement >= 5.0F) {
      accepted = true; // FIX: promote path is the accepted sync result.
      st.state = "promoting";
      set_status(st);
      if (rollback_stack_) {
        AgentConfigSnapshot snap;
        snap.snapshot_id = AgentIdentity::new_uuid();
        snap.taken_at = std::chrono::system_clock::now();
        const unsigned int hw = std::thread::hardware_concurrency();
        snap.worker_count = hw == 0 ? 2 : static_cast<int>(hw);
        snap.cache_size_pct = 100;
        snap.exec_rate_pct = 100;
        snap.applied_mutation_id = mutation.mutation_id;
        rollback_stack_->push(snap);
      }
      log("mutation_promoted", mutation.mutation_id,
          "improvement=" + std::to_string(improvement));
	    } else {
      accepted = false; // FIX: rollback path is the rolled_back sync result.
	      st.state = "rolling_back";
	      set_status(st);
	      log("mutation_rolled_back", mutation.mutation_id,
	          "improvement=" + std::to_string(improvement) +
	              " correctness=" + (correctness ? "ok" : "failed"));
	    }
  } catch (const std::exception &e) {
    accepted = false; // FIX: exceptions roll back the mutation outcome.
    log("mutation_rolled_back", mutation.mutation_id, e.what());
  } catch (...) {
    accepted = false; // FIX: unknown exceptions roll back the mutation outcome.
    log("mutation_rolled_back", mutation.mutation_id, "unknown_exception");
  }

  std::function<void(const PendingMutation &, bool)> on_complete; // FIX: call completion outside the mutex.
  {
    std::lock_guard<std::mutex> lock(mutex_); // FIX: safely copy the callback.
    on_complete = on_complete_; // FIX: preserve callback while avoiding reentrant lock.
  }
  if (on_complete) // FIX: send accepted/rolled_back to enrollment after final decision.
    on_complete(mutation, accepted); // FIX: controller sync must receive final result.
  MutationRuntimeStatus idle;
  set_status(idle);
  running_.store(false);
}

float ShadowRunner::target_metric(const PerformanceSnapshot &snapshot,
                                  const std::string &action) noexcept {
  if (action == "increase_workers")
    return snapshot.cpu_pct_avg;
  if (action == "reduce_cache_size")
    return snapshot.mem_used_pct_avg;
  if (action == "throttle_exec_rate")
    return snapshot.iowait_pct_avg;
  return snapshot.cpu_pct_avg;
}

bool ShadowRunner::improvement_is_better(const std::string &action) noexcept {
  return action == "increase_workers" || action == "reduce_cache_size" ||
         action == "throttle_exec_rate";
}

bool ShadowRunner::correctness_ok(const PerformanceSnapshot &before,
                                  const PerformanceSnapshot &after,
                                  const std::string &action) noexcept {
  if (!improvement_is_better(action))
    return false;
  const auto valid_pct = [](float value) {
    return std::isfinite(value) && value >= 0.0F && value <= 100.0F;
  };
  if (!valid_pct(after.cpu_pct_avg) || !valid_pct(after.mem_used_pct_avg) ||
      !valid_pct(after.iowait_pct_avg) || after.thread_count <= 0) {
    return false;
  }
  if (after.sampled_at.time_since_epoch().count() == 0)
    return false;

  const int max_threads = Config::read_int("TSH_MAX_THREADS", 512, 1, 100000);
  if (after.thread_count > max_threads || after.mem_used_pct_avg >= 98.0F)
    return false;

  if (before.thread_count > 0 && after.thread_count > before.thread_count * 4)
    return false;
  return true;
}

void ShadowRunner::set_status(const MutationRuntimeStatus &status) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  status_ = status;
}

void ShadowRunner::log(const std::string &action, const std::string &detail,
                       const std::string &result) const noexcept {
  if (audit_logger_)
    audit_logger_->log_event("system", action, detail, result);
  else
    std::cerr << "[ShadowRunner] " << action << " " << detail << " "
              << result << "\n";
}

} // namespace tsh
