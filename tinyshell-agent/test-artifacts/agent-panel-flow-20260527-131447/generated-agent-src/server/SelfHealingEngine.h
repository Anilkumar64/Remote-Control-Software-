#pragma once

#include "ExecutionEventBus.h"
#include "StructuredAuditLogger.h"
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace tsh {

class AgentEnrollment;
class HttpApi;

enum class HealMode { WATCH, HEAL, EMERGENCY };

struct HealingEvent {
  std::string event_id;
  std::string iso8601_time;
  HealMode mode_at_time = HealMode::WATCH;
  std::string component;
  std::string issue;
  std::string action_taken;
  bool resolved = false;
  int attempt_number = 0;
};

class SelfHealingEngine {
public:
  SelfHealingEngine() noexcept;
  ~SelfHealingEngine() noexcept;

  SelfHealingEngine(const SelfHealingEngine &) = delete;
  SelfHealingEngine &operator=(const SelfHealingEngine &) = delete;
  SelfHealingEngine(SelfHealingEngine &&other) noexcept;
  SelfHealingEngine &operator=(SelfHealingEngine &&other) noexcept;

  void set_executable_path(const char *path) noexcept;

  // Non-owning pointers. Server::run() owns these objects and stops this engine
  // before the pointed-to objects are destroyed.
  void start(std::shared_ptr<HttpApi> http_api,
             std::shared_ptr<AgentEnrollment> enrollment,
             std::shared_ptr<StructuredAuditLogger> audit_logger,
             std::shared_ptr<ExecutionEventBus> event_bus) noexcept;
  void stop() noexcept;

  std::string history_json() const noexcept;

private:
  void loop() noexcept;
  void run_process_checks() noexcept;
  void run_network_checks() noexcept;
  void run_storage_checks() noexcept;
  void check_config_integrity_once() noexcept;
  void enter_mode(HealMode next, const std::string &reason) noexcept;
  void record_event(const std::string &component, const std::string &issue,
                    const std::string &action, bool resolved,
                    int attempt) noexcept;
  void publish_security(const std::string &state,
                        const std::string &detail) noexcept;
  void heal_component(const std::string &component,
                      const std::string &issue) noexcept;
  void run_emergency_actions() noexcept;
  void persist_history_locked() const noexcept;
  void load_history() noexcept;
  void log(const std::string &action, const std::string &detail,
           const std::string &result) const noexcept;

  std::shared_ptr<HttpApi> http_api_;
  std::shared_ptr<AgentEnrollment> enrollment_;
  std::shared_ptr<StructuredAuditLogger> audit_logger_;
  std::shared_ptr<ExecutionEventBus> event_bus_;
  std::string executable_path_;
  std::string executable_sha256_;
  std::string audit_log_path_;

  std::atomic<bool> running_{false};
  std::atomic<bool> thread_done_{true};
  std::atomic<bool> logging_paused_{false};
  std::atomic<HealMode> mode_{HealMode::WATCH};
  std::thread worker_;

  mutable std::mutex mutex_;
  std::deque<HealingEvent> history_;
  std::deque<unsigned long long> rss_window_;
  std::map<std::string, int> failed_heal_attempts_;
  std::string pending_component_;
  std::string pending_issue_;
  int healthy_cycles_in_heal_ = 0;
  int thread_high_checks_ = 0;
  int cpu_spike_checks_ = 0;
  int controller_failures_ = 0;
  std::string last_public_ip_;
  unsigned long long last_primary_rx_ = 0;
  std::chrono::steady_clock::time_point last_rx_change_;
  std::array<unsigned long long, 8> last_cpu_times_{};
  bool have_last_cpu_times_ = false;
  std::chrono::steady_clock::time_point next_emergency_action_;
  int emergency_attempts_ = 0;
  std::string cached_controller_ip_;
  bool checked_config_integrity_ = false;
};

const char *heal_mode_name(HealMode mode) noexcept;

} // namespace tsh
