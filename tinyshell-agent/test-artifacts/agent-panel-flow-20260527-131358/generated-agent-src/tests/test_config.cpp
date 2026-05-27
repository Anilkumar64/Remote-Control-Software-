#include "config/tsh_config.h"

#include <cstdlib>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void unset_env(const char *name) { unsetenv(name); }

void set_env(const char *name, const char *value) { setenv(name, value, 1); }

void clear_config_env() {
  const std::vector<const char *> names = {
      "TSH_PORT",
      "TSH_BIND_ADDR",
      "TSH_HTTP_PORT",
      "TSH_API_BIND_ADDR",
      "TSH_API_TOKEN",
      "TSH_ADMIN_TOKEN",
      "TSH_VIEWER_TOKEN",
      "TSH_AUDIT_LOG",
      "TSH_RISK_THRESHOLD",
      "TSH_EXEC_TIMEOUT_MS",
      "TSH_TCP_WORKERS",
      "TSH_MAX_TCP_CLIENTS",
      "TSH_TCP_IO_TIMEOUT_SEC",
      "TSH_TEST_INT",
      "TSH_TEST_STRING",
      "TSH_TEST_BOOL"};

  for (const char *name : names) {
    unset_env(name);
  }
}

bool test_read_int_returns_default_when_env_var_not_set() {
  unset_env("TSH_TEST_INT");
  return tsh::Config::read_int("TSH_TEST_INT", 42, 1, 100) == 42;
}

bool test_read_int_returns_parsed_value_when_set() {
  set_env("TSH_TEST_INT", "17");
  const bool passed = tsh::Config::read_int("TSH_TEST_INT", 42, 1, 100) == 17;
  unset_env("TSH_TEST_INT");
  return passed;
}

bool test_read_int_clamps_to_min_when_value_below_min() {
  set_env("TSH_TEST_INT", "-5");
  const bool passed = tsh::Config::read_int("TSH_TEST_INT", 42, 1, 100) == 1;
  unset_env("TSH_TEST_INT");
  return passed;
}

bool test_read_int_clamps_to_max_when_value_above_max() {
  set_env("TSH_TEST_INT", "500");
  const bool passed = tsh::Config::read_int("TSH_TEST_INT", 42, 1, 100) == 100;
  unset_env("TSH_TEST_INT");
  return passed;
}

bool test_read_int_returns_default_on_non_numeric_value() {
  set_env("TSH_TEST_INT", "abc");
  const bool passed = tsh::Config::read_int("TSH_TEST_INT", 42, 1, 100) == 42;
  unset_env("TSH_TEST_INT");
  return passed;
}

bool test_read_string_returns_default_when_not_set() {
  unset_env("TSH_TEST_STRING");
  return tsh::Config::read_string("TSH_TEST_STRING", "fallback") ==
         "fallback";
}

bool test_read_string_returns_value_when_set() {
  set_env("TSH_TEST_STRING", "value");
  const bool passed =
      tsh::Config::read_string("TSH_TEST_STRING", "fallback") == "value";
  unset_env("TSH_TEST_STRING");
  return passed;
}

bool test_read_string_returns_default_when_set_to_empty_string() {
  set_env("TSH_TEST_STRING", "");
  const bool passed =
      tsh::Config::read_string("TSH_TEST_STRING", "fallback") == "fallback";
  unset_env("TSH_TEST_STRING");
  return passed;
}

bool test_read_bool_returns_true_for_true_values() {
  const std::vector<const char *> values = {"1", "true", "yes", "TRUE",
                                           "YES"};
  for (const char *value : values) {
    set_env("TSH_TEST_BOOL", value);
    if (!tsh::Config::read_bool("TSH_TEST_BOOL", false)) {
      unset_env("TSH_TEST_BOOL");
      return false;
    }
  }
  unset_env("TSH_TEST_BOOL");
  return true;
}

bool test_read_bool_returns_false_for_false_values() {
  const std::vector<const char *> values = {"0", "false", "no"};
  for (const char *value : values) {
    set_env("TSH_TEST_BOOL", value);
    if (tsh::Config::read_bool("TSH_TEST_BOOL", true)) {
      unset_env("TSH_TEST_BOOL");
      return false;
    }
  }
  unset_env("TSH_TEST_BOOL");
  return true;
}

bool test_read_bool_returns_default_for_unrecognized_value() {
  set_env("TSH_TEST_BOOL", "maybe");
  const bool first = tsh::Config::read_bool("TSH_TEST_BOOL", true);
  const bool second = tsh::Config::read_bool("TSH_TEST_BOOL", false);
  unset_env("TSH_TEST_BOOL");
  return first && !second;
}

bool test_load_from_env_returns_correct_defaults_when_no_env_vars_set() {
  clear_config_env();
  const tsh::ServerConfig cfg = tsh::Config::load_from_env();
  return cfg.server_port == 4444 && cfg.server_bind_addr == "0.0.0.0" &&
         cfg.http_port == 8080 && cfg.api_bind_addr == "0.0.0.0" &&
         cfg.api_token.empty() && cfg.admin_token.empty() &&
         cfg.viewer_token.empty() &&
         cfg.audit_log_path == "/var/log/tsh/audit.log" &&
         cfg.risk_threshold == 70 && cfg.exec_timeout_ms == 5000 &&
         cfg.tcp_workers >= 2 && cfg.max_tcp_clients == 256 &&
         cfg.tcp_io_timeout_sec == 30;
}

bool test_load_from_env_reads_tsh_port_correctly() {
  clear_config_env();
  set_env("TSH_PORT", "5555");
  const tsh::ServerConfig cfg = tsh::Config::load_from_env();
  clear_config_env();
  return cfg.server_port == 5555;
}

bool test_require_server_secrets_throws_when_api_token_empty() {
  tsh::ServerConfig cfg;
  try {
    cfg.require_server_secrets();
  } catch (const std::runtime_error &) {
    return true;
  } catch (...) {
    return false;
  }
  return false;
}

bool test_require_server_secrets_does_not_throw_when_api_token_set() {
  tsh::ServerConfig cfg;
  cfg.api_token = "secret";
  std::ostringstream captured;
  std::streambuf *old = std::cerr.rdbuf(captured.rdbuf());
  bool passed = true;
  try {
    cfg.require_server_secrets();
  } catch (...) {
    passed = false;
  }
  std::cerr.rdbuf(old);
  return passed;
}

bool run_test(const std::string &name, bool (*test)()) {
  const bool passed = test();
  std::cout << (passed ? "PASS" : "FAIL") << ' ' << name << '\n';
  return passed;
}

} // namespace

int main() {
  bool all_passed = true;
  all_passed &= run_test("read_int_returns_default_when_env_var_not_set",
                         test_read_int_returns_default_when_env_var_not_set);
  all_passed &= run_test("read_int_returns_parsed_value_when_set",
                         test_read_int_returns_parsed_value_when_set);
  all_passed &= run_test("read_int_clamps_to_min_when_value_below_min",
                         test_read_int_clamps_to_min_when_value_below_min);
  all_passed &= run_test("read_int_clamps_to_max_when_value_above_max",
                         test_read_int_clamps_to_max_when_value_above_max);
  all_passed &= run_test("read_int_returns_default_on_non_numeric_value",
                         test_read_int_returns_default_on_non_numeric_value);
  all_passed &= run_test("read_string_returns_default_when_not_set",
                         test_read_string_returns_default_when_not_set);
  all_passed &= run_test("read_string_returns_value_when_set",
                         test_read_string_returns_value_when_set);
  all_passed &= run_test(
      "read_string_returns_default_when_set_to_empty_string",
      test_read_string_returns_default_when_set_to_empty_string);
  all_passed &= run_test("read_bool_returns_true_for_true_values",
                         test_read_bool_returns_true_for_true_values);
  all_passed &= run_test("read_bool_returns_false_for_false_values",
                         test_read_bool_returns_false_for_false_values);
  all_passed &= run_test("read_bool_returns_default_for_unrecognized_value",
                         test_read_bool_returns_default_for_unrecognized_value);
  all_passed &= run_test(
      "load_from_env_returns_correct_defaults_when_no_env_vars_set",
      test_load_from_env_returns_correct_defaults_when_no_env_vars_set);
  all_passed &= run_test("load_from_env_reads_tsh_port_correctly",
                         test_load_from_env_reads_tsh_port_correctly);
  all_passed &= run_test("require_server_secrets_throws_when_api_token_empty",
                         test_require_server_secrets_throws_when_api_token_empty);
  all_passed &= run_test(
      "require_server_secrets_does_not_throw_when_api_token_set",
      test_require_server_secrets_does_not_throw_when_api_token_set);

  return all_passed ? 0 : 1;
}
