#pragma once

#include "MutationReceiver.h"
#include "PerformanceSampler.h"
#include "RollbackStack.h"
#include "ShadowRunner.h"
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tsh {

class HttpApi;
class AgentEnrollment;

struct MutationRule {
  std::string id;
  std::string metric;
  float threshold = 0.0F;
  int consecutive_samples = 1;
  std::string action;
  float delta = 0.0F;
  int cooldown_seconds = 60;
};

class MutationGene {
public:
  MutationGene() noexcept;
  ~MutationGene() noexcept;

  MutationGene(const MutationGene &) = delete;
  MutationGene &operator=(const MutationGene &) = delete;
  MutationGene(MutationGene &&) noexcept = delete;
  MutationGene &operator=(MutationGene &&) noexcept = delete;

  void start(std::shared_ptr<ExecutionEventBus> event_bus,
             std::shared_ptr<StructuredAuditLogger> audit_logger,
             std::shared_ptr<HttpApi> http_api,
             std::shared_ptr<AgentEnrollment> enrollment = nullptr) noexcept;
  void stop() noexcept;

private:
  void evaluator_loop() noexcept;
  void load_rulebook() noexcept;
  std::vector<MutationRule> default_rules() const;
  bool rule_triggered(const MutationRule &rule) const noexcept;
  PendingMutation make_pending(const MutationRule &rule) const;
  void log(const std::string &action, const std::string &detail,
           const std::string &result) const noexcept;

  PerformanceSampler sampler_;
  RollbackStack rollback_stack_;
  ShadowRunner shadow_runner_;
  std::unique_ptr<MutationReceiver> receiver_;
  mutable std::mutex rules_mutex_;
  std::vector<MutationRule> rules_;
  std::map<std::string, std::chrono::steady_clock::time_point> cooldowns_;
  std::atomic<bool> running_{false};
  std::atomic<bool> evaluator_done_{true};
  std::thread evaluator_;
  std::shared_ptr<StructuredAuditLogger> audit_logger_;
  std::shared_ptr<ExecutionEventBus> event_bus_;
  std::shared_ptr<HttpApi> http_api_;
  std::shared_ptr<AgentEnrollment> enrollment_;
};

} // namespace tsh
