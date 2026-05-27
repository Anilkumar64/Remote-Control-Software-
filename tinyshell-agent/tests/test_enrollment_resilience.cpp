#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

std::string read_file(const char *path) {
  std::ifstream in(path);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

bool contains(const std::string &haystack, const std::string &needle) {
  return haystack.find(needle) != std::string::npos;
}

bool ordered(const std::string &text, const std::string &first,
             const std::string &second) {
  const auto a = text.find(first);
  const auto b = text.find(second);
  return a != std::string::npos && b != std::string::npos && a < b;
}

bool test_agent_enrollment_has_bounded_io() {
  const std::string text = read_file("server/AgentEnrollment.h");
  return contains(text, "connect_with_timeout") &&
         contains(text, "TSH_ENROLLMENT_CONNECT_TIMEOUT_MS") &&
         contains(text, "TSH_ENROLLMENT_IO_TIMEOUT_SEC") &&
         contains(text, "ssl_write_all");
}

bool test_agent_enrollment_tracks_real_offline_duration() {
  const std::string text = read_file("server/AgentEnrollment.h");
  return contains(text, "update_offline_duration_locked") &&
         contains(text, "now - offline_since_") &&
         !contains(text, "separation_minutes_.fetch_add");
}

bool test_agent_enrollment_refreshes_public_endpoint() {
  const std::string text = read_file("server/AgentEnrollment.h");
  return contains(text, "refresh_public_endpoint_if_due") &&
         contains(text, "TSH_PUBLIC_ENDPOINT_REFRESH_SEC") &&
         contains(text, "next_public_discovery_");
}

bool test_controller_authenticates_before_sync_ack() {
  const std::string text = read_file("server/HttpApi.h");
  return ordered(text, "const auto ticket_it = enrollment_tickets_.find(agent_id);",
                 "if (body.find(\"\\\"pending_sync\\\"\") != std::string::npos)") &&
         ordered(text, "invalid_enrollment_token",
                 "pending_sync_acks_[agent_id] = true");
}

bool test_controller_clears_stale_public_metadata() {
  const std::string text = read_file("server/HttpApi.h");
  return contains(text, "body.find(\"\\\"public_ip\\\"\") != std::string::npos") &&
         contains(text, "agent.public_ip = json_string_field(body, \"public_ip\")") &&
         contains(text, "agent.turn_server = json_string_field(body, \"turn_server\")");
}

bool test_controller_api_fails_closed_exec() {
  const std::string main_text = read_file("server/controller_api_main.cpp");
  const std::string api_text = read_file("server/HttpApi.h");
  return contains(main_text, "setenv(\"TSH_CONTROLLER_API_MODE\", \"1\", 1)") &&
         contains(main_text, "setenv(\"TSH_DISABLE_HTTP_EXEC\", \"1\", 1)") &&
         contains(api_text, "controller_api_mode()") &&
         contains(api_text, "controller_api_does_not_dispatch_") &&
         contains(api_text, "commands\\\"}") &&
         !contains(api_text, "target_agent = \"local\";\n        if (cmd.empty())");
}

bool test_agent_enrollment_recovers_offline_mode() {
  const std::string text = read_file("server/AgentEnrollment.h");
  return contains(text, "offline_mode_.exchange(false)") &&
         contains(text, "TSH_OFFLINE_RECOVERY_INTERVAL_SEC") &&
         contains(text, "OFFLINE_RECOVERY_PROBE");
}

bool test_pending_sync_exposes_object_history() {
  const std::string text = read_file("server/AgentEnrollment.h");
  return contains(text, "append_history_objects") &&
         contains(text, "],\\\"mutation_history\\\":[") &&
         contains(text, "],\\\"healing_history\\\":[");
}

bool test_agent_registry_redacts_turn_password() {
  const std::string text = read_file("server/HttpApi.h");
  const auto start = text.find("static std::string agent_record_json");
  const auto end = text.find("return json.str();", start);
  if (start == std::string::npos || end == std::string::npos)
    return false;
  const std::string body = text.substr(start, end - start);
  return contains(body, "turn_password_configured") &&
         !contains(body, "\\\"turn_password\\\":\\\"");
}

bool test_agent_enrollment_redacts_turn_password() {
  const std::string text = read_file("server/AgentEnrollment.h");
  return contains(text, "turn_password_configured") &&
         !contains(text, "\\\"turn_password\\\":\\\"");
}

bool test_controller_stores_mutation_history_for_gui() {
  const std::string text = read_file("server/HttpApi.h");
  return contains(text, "agent.mutation_history = safe_json_array_or_empty") &&
         contains(text, "\\\"mutation_history\\\":") &&
         contains(text, "\\\"mutation_history_json\\\":");
}

bool run_test(const std::string &name, bool (*test)()) {
  const bool ok = test();
  std::cout << (ok ? "PASS " : "FAIL ") << name << '\n';
  return ok;
}

} // namespace

int main() {
  bool ok = true;
  ok &= run_test("agent_enrollment_has_bounded_io",
                 test_agent_enrollment_has_bounded_io);
  ok &= run_test("agent_enrollment_tracks_real_offline_duration",
                 test_agent_enrollment_tracks_real_offline_duration);
  ok &= run_test("agent_enrollment_refreshes_public_endpoint",
                 test_agent_enrollment_refreshes_public_endpoint);
  ok &= run_test("controller_authenticates_before_sync_ack",
                 test_controller_authenticates_before_sync_ack);
  ok &= run_test("controller_clears_stale_public_metadata",
                 test_controller_clears_stale_public_metadata);
  ok &= run_test("controller_api_fails_closed_exec",
                 test_controller_api_fails_closed_exec);
  ok &= run_test("agent_enrollment_recovers_offline_mode",
                 test_agent_enrollment_recovers_offline_mode);
  ok &= run_test("pending_sync_exposes_object_history",
                 test_pending_sync_exposes_object_history);
  ok &= run_test("agent_registry_redacts_turn_password",
                 test_agent_registry_redacts_turn_password);
  ok &= run_test("agent_enrollment_redacts_turn_password",
                 test_agent_enrollment_redacts_turn_password);
  ok &= run_test("controller_stores_mutation_history_for_gui",
                 test_controller_stores_mutation_history_for_gui);
  return ok ? 0 : 1;
}
