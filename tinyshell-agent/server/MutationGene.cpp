#include "MutationGene.h"

#include "../config/AgentBirthConfig.h"
#include "AgentEnrollment.h"
#include "AgentIdentity.h"
#include "HttpApi.h"
#include <algorithm>
#include <cctype>
#include <iostream>
#include <sstream>

namespace tsh {
namespace {

std::string field_string(const std::string &body, const std::string &key) {
  const std::string needle = "\"" + key + "\"";
  const auto key_pos = body.find(needle);
  if (key_pos == std::string::npos)
    return {};
  const auto colon = body.find(':', key_pos + needle.size());
  const auto quote = body.find('"', colon == std::string::npos ? key_pos : colon);
  if (quote == std::string::npos)
    return {};
  std::string out;
  bool escaped = false;
  for (std::size_t i = quote + 1; i < body.size(); ++i) {
    const char c = body[i];
    if (escaped) {
      out.push_back(c);
      escaped = false;
    } else if (c == '\\') {
      escaped = true;
    } else if (c == '"') {
      return out;
    } else {
      out.push_back(c);
    }
  }
  return {};
}

double field_number(const std::string &body, const std::string &key,
                    double fallback) {
  const std::string needle = "\"" + key + "\"";
  const auto key_pos = body.find(needle);
  if (key_pos == std::string::npos)
    return fallback;
  const auto colon = body.find(':', key_pos + needle.size());
  if (colon == std::string::npos)
    return fallback;
  const auto start = body.find_first_of("-0123456789", colon + 1);
  if (start == std::string::npos)
    return fallback;
  try {
    return std::stod(body.substr(start));
  } catch (...) {
    return fallback;
  }
}

bool allowed_rule(const MutationRule &rule) {
  const bool metric_ok = rule.metric == "cpu_pct" ||
                         rule.metric == "mem_used_pct" ||
                         rule.metric == "iowait_pct";
  const bool action_ok = rule.action == "increase_workers" ||
                         rule.action == "reduce_cache_size" ||
                         rule.action == "throttle_exec_rate";
  return !rule.id.empty() && metric_ok && action_ok && rule.threshold > 0.0F &&
         rule.consecutive_samples > 0 && rule.cooldown_seconds >= 0;
}

std::vector<std::string> top_level_json_objects(const std::string &json) {
  std::vector<std::string> objects;
  bool in_string = false;
  bool escaped = false;
  int depth = 0;
  std::size_t object_begin = std::string::npos;
  for (std::size_t i = 0; i < json.size(); ++i) {
    const char c = json[i];
    if (in_string) {
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '"') {
        in_string = false;
      }
      continue;
    }
    if (c == '"') {
      in_string = true;
      continue;
    }
    if (c == '{') {
      if (depth == 0)
        object_begin = i;
      ++depth;
      continue;
    }
    if (c == '}') {
      if (depth <= 0)
        return {};
      --depth;
      if (depth == 0 && object_begin != std::string::npos) {
        objects.push_back(json.substr(object_begin, i - object_begin + 1));
        object_begin = std::string::npos;
      }
    }
  }
  return depth == 0 && !in_string ? objects : std::vector<std::string>{};
}

float metric_value(const PerformanceSnapshot &s, const std::string &metric) {
  if (metric == "cpu_pct")
    return s.cpu_pct_avg;
  if (metric == "mem_used_pct")
    return s.mem_used_pct_avg;
  if (metric == "iowait_pct")
    return s.iowait_pct_avg;
  return 0.0F;
}

} // namespace

MutationGene::MutationGene() noexcept : rollback_stack_(nullptr) {}

MutationGene::~MutationGene() noexcept { stop(); }

void MutationGene::start(std::shared_ptr<ExecutionEventBus> event_bus,
                         std::shared_ptr<StructuredAuditLogger> audit_logger,
                         std::shared_ptr<HttpApi> http_api,
                         std::shared_ptr<AgentEnrollment> enrollment) noexcept {
  bool expected = false;
  if (!running_.compare_exchange_strong(expected, true))
    return;
  audit_logger_ = std::move(audit_logger);
  event_bus_ = std::move(event_bus);
  http_api_ = std::move(http_api);
  enrollment_ = std::move(enrollment);
  rollback_stack_.set_audit_logger(audit_logger_.get());
  shadow_runner_.configure(&rollback_stack_, audit_logger_.get());
  shadow_runner_.set_completion_callback( // FIX: record final async shadow result instead of submitted.
      [this](const PendingMutation &mutation, bool accepted) noexcept { // FIX: callback runs on ShadowRunner worker thread.
        auto enrollment = enrollment_; // FIX: keep enrollment alive for the record call.
        if (!enrollment) // FIX: tests and partial runtimes may omit enrollment.
          return; // FIX: no sync sink is available.
        std::ostringstream json; // FIX: build controller-visible mutation history JSON.
        json << "{\"mutation_id\":\"" << mutation.mutation_id // FIX: identify the mutation in sync history.
             << "\",\"rule_id\":\"" << mutation.rule_id // FIX: preserve rule provenance for GUI history.
             << "\",\"action\":\"" << mutation.action // FIX: preserve action for GUI history.
             << "\",\"result\":\"" << (accepted ? "accepted" : "rolled_back") // FIX: send final outcome, not submitted.
             << "\"}";
        enrollment->record_mutation_result(json.str()); // FIX: pending sync counters now reflect final outcome.
      });
  shadow_runner_.set_drop_callback( // FIX: record mutations rejected because another shadow run is active.
      [this](const PendingMutation &mutation, const std::string &reason) noexcept { // FIX: callback runs from submit path.
        auto enrollment = enrollment_; // FIX: keep enrollment alive for the record call.
        if (!enrollment) // FIX: tests and partial runtimes may omit enrollment.
          return; // FIX: no sync sink is available.
        std::ostringstream json; // FIX: build controller-visible drop history JSON.
        json << "{\"mutation_id\":\"" << mutation.mutation_id // FIX: identify the dropped mutation.
             << "\",\"rule_id\":\"" << mutation.rule_id // FIX: preserve rule provenance for GUI history.
             << "\",\"action\":\"" << mutation.action // FIX: preserve action for GUI history.
             << "\",\"result\":\"" << reason // FIX: distinguish dropped_busy from rolled_back.
             << "\"}";
        enrollment->record_mutation_result(json.str()); // FIX: avoid silent mutation loss on shadow_busy.
      });
  sampler_.start(event_bus_.get(), audit_logger_.get());
  load_rulebook();
  receiver_ = std::make_unique<MutationReceiver>(&shadow_runner_, &sampler_,
                                                 audit_logger_.get());
  if (http_api_) {
    http_api_->set_mutation_handlers(
        [this](const std::string &body, int *status) {
          return receiver_ ? receiver_->handle_post(body, status)
                           : std::string("{\"error\":\"mutation_unavailable\"}");
        },
        [this]() { return shadow_runner_.status(); });
  }
  evaluator_done_.store(false);
  evaluator_ = std::thread([this]() { evaluator_loop(); });
}

void MutationGene::stop() noexcept {
  running_.store(false);
  if (evaluator_.joinable()) {
    evaluator_.join();
  }
	  if (http_api_)
	    http_api_->clear_mutation_handlers();
  shadow_runner_.stop();
  sampler_.stop();
  rollback_stack_.set_audit_logger(nullptr);
  receiver_.reset();
  enrollment_.reset();
  http_api_.reset();
  event_bus_.reset();
  audit_logger_.reset();
}

void MutationGene::evaluator_loop() noexcept {
  while (running_.load()) {
    try {
      const auto now = std::chrono::steady_clock::now();
      std::vector<MutationRule> rules_snapshot;
      {
        std::lock_guard<std::mutex> lock(rules_mutex_);
        rules_snapshot = rules_;
      }
      for (const auto &rule : rules_snapshot) {
        {
          std::lock_guard<std::mutex> lock(rules_mutex_);
          const auto it = cooldowns_.find(rule.id);
          if (it != cooldowns_.end() &&
              std::chrono::duration_cast<std::chrono::seconds>(now - it->second)
                      .count() < rule.cooldown_seconds) {
            continue;
          }
        }
        if (!rule_triggered(rule))
          continue;
        if (enrollment_ && enrollment_->conservative_mode() &&
            rule.action == "increase_workers") {
          log("mutate_skipped", rule.id, "conservative_mode");
          continue;
        }
        PendingMutation pending = make_pending(rule);
        if (MutationReceiver::references_excluded_component(pending)) {
          log("mutate_rejected", pending.mutation_id, "excluded_component");
          continue;
        }
        {
          std::lock_guard<std::mutex> lock(rules_mutex_);
          cooldowns_[rule.id] = now;
        }
        shadow_runner_.submit(pending, &sampler_);
      }
    } catch (const std::exception &e) {
      log("mutation_evaluator", e.what(), "error");
    } catch (...) {
      log("mutation_evaluator", "unknown exception", "error");
    }
    for (int i = 0; i < 30 && running_.load(); ++i)
      std::this_thread::sleep_for(std::chrono::seconds(1));
  }
  evaluator_done_.store(true);
}

void MutationGene::load_rulebook() noexcept {
  std::vector<MutationRule> loaded_rules;
  const std::string json = tsh::birth::MUTATION_RULEBOOK_JSON
                               ? tsh::birth::MUTATION_RULEBOOK_JSON
                               : "";
  for (const std::string &obj : top_level_json_objects(json)) {
    MutationRule rule;
    rule.id = field_string(obj, "id");
    rule.metric = field_string(obj, "metric");
    rule.threshold = static_cast<float>(field_number(obj, "threshold", 0.0));
    rule.consecutive_samples =
        static_cast<int>(field_number(obj, "consecutive_samples", 0.0));
    rule.action = field_string(obj, "action");
    rule.delta = static_cast<float>(field_number(obj, "delta", 0.0));
    rule.cooldown_seconds =
        static_cast<int>(field_number(obj, "cooldown_seconds", 60.0));
    if (allowed_rule(rule))
      loaded_rules.push_back(rule);
  }
  if (loaded_rules.empty()) {
    loaded_rules = default_rules();
    if (!json.empty())
      log("mutation_rulebook", "malformed birth rulebook", "defaulted");
  }
  std::lock_guard<std::mutex> lock(rules_mutex_);
  rules_ = std::move(loaded_rules);
  cooldowns_.clear();
}

std::vector<MutationRule> MutationGene::default_rules() const {
  return {{"rule_001", "cpu_pct", 85.0F, 3, "increase_workers", 2.0F, 300},
          {"rule_002", "mem_used_pct", 85.0F, 5, "reduce_cache_size", -25.0F,
           300},
          {"rule_003", "iowait_pct", 40.0F, 3, "throttle_exec_rate", -20.0F,
           300}};
}

bool MutationGene::rule_triggered(const MutationRule &rule) const noexcept {
  const auto samples =
      sampler_.recent_snapshots(static_cast<std::size_t>(rule.consecutive_samples));
  if (samples.size() < static_cast<std::size_t>(rule.consecutive_samples))
    return false;
  return std::all_of(samples.begin(), samples.end(), [&](const auto &s) {
    return metric_value(s, rule.metric) > rule.threshold;
  });
}

PendingMutation MutationGene::make_pending(const MutationRule &rule) const {
  PendingMutation pending;
  pending.mutation_id = AgentIdentity::new_uuid();
  pending.rule_id = rule.id;
  pending.action = rule.action;
  pending.delta = rule.delta;
  pending.created_at = std::chrono::system_clock::now();
  return pending;
}

void MutationGene::log(const std::string &action, const std::string &detail,
                       const std::string &result) const noexcept {
  if (audit_logger_)
    audit_logger_->log_event("system", action, detail, result);
  else
    std::cerr << "[MutationGene] " << action << " " << detail << " "
              << result << "\n";
}

} // namespace tsh
