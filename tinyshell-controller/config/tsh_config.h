#pragma once
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace tsh {

inline std::string trim_config_value(std::string value) {
  while (!value.empty() &&
         (value.back() == '\n' || value.back() == '\r' ||
          value.back() == ' ' || value.back() == '\t')) {
    value.pop_back();
  }
  std::size_t start = 0;
  while (start < value.size() &&
         (value[start] == ' ' || value[start] == '\t' ||
          value[start] == '\n' || value[start] == '\r')) {
    ++start;
  }
  if (start > 0)
    value.erase(0, start);
  return value;
}

struct Config {
  int server_port = 4444;
  int http_port = 8080;
  std::string server_bind_addr = "127.0.0.1";
  std::string api_bind_addr = "127.0.0.1";
  std::string api_token;
  std::string zk_secret;
  std::string admin_token;
  std::string viewer_token;
  std::string job_signing_key;
  std::string audit_log_path = "tsh_security_audit.log";
  std::string zk_ledger_path = "tsh_zk_audit.ledger";

  // Load configuration from environment variables.
  // Optional variables fall back to their defaults when unset.
  static Config load_from_env() {
    Config cfg;

    cfg.server_port = read_int("TSH_PORT", cfg.server_port, 1, 65535);
    cfg.http_port = read_int("TSH_API_PORT", cfg.http_port, 1, 65535);
    cfg.server_bind_addr = read_string("TSH_BIND_ADDR", cfg.server_bind_addr);
    cfg.api_bind_addr = read_string("TSH_API_BIND_ADDR", cfg.api_bind_addr);
    cfg.api_token = read_string("TSH_API_TOKEN", "");
    cfg.zk_secret = read_string("TSH_ZK_SECRET", "");
    cfg.audit_log_path = read_string("TSH_AUDIT_LOG", "tsh_security_audit.log");
    cfg.zk_ledger_path = read_string("TSH_ZK_LEDGER", "tsh_zk_audit.ledger");
    cfg.admin_token = read_string("TSH_ADMIN_TOKEN", "");
    cfg.viewer_token = read_string("TSH_VIEWER_TOKEN", "");
    cfg.job_signing_key = read_string("TSH_JOB_SIGNING_KEY", "");

    return cfg;
  }

  static bool load_turn_config() {
    const char *home = std::getenv("HOME");
    const std::vector<std::string> paths = {
        "/etc/tsh/turn_config.env",
        std::string(home ? home : "") + "/.tsh/turn_config.env"};

    for (const auto &path : paths) {
      if (path.empty())
        continue;
      std::ifstream f(path);
      if (!f.is_open())
        continue;

      bool found_turn_value = false;
      std::string line;
      while (std::getline(f, line)) {
        line = trim_config_value(line);
        if (line.empty() || line[0] == '#')
          continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos)
          continue;
        const std::string key = trim_config_value(line.substr(0, eq));
        const std::string val = trim_config_value(line.substr(eq + 1));
        if (key.empty())
          continue;
        setenv(key.c_str(), val.c_str(), 0);
        if (key.rfind("TSH_TURN_", 0) == 0 || key == "TSH_STUN_URL")
          found_turn_value = true;
      }
      if (found_turn_value) {
        std::cout << "[Config] Loaded TURN config from: " << path << "\n";
        return true;
      }
    }

    bool found_env = false;
    for (const char *name : {"TSH_STUN_URL", "TSH_TURN_URL",
                             "TSH_TURN_USERNAME", "TSH_TURN_PASSWORD"}) {
      const char *value = std::getenv(name);
      if (value && std::strlen(value) > 0)
        found_env = true;
    }
    if (found_env)
      std::cout << "[Config] Loaded TURN config from environment\n";
    return found_env;
  }

  static std::string read_string(const char *name,
                                 const std::string &fallback) {
    if (const char *file_var =
            std::getenv((std::string(name) + "_FILE").c_str()))
      return read_secret_file(name, file_var);
    if (const char *value = std::getenv(name))
      return trim_config_value(value);
    return fallback;
  }

  static int read_int(const char *name, int fallback, int min_value,
                      int max_value) {
    const auto raw = read_string(name, "");
    if (raw.empty())
      return fallback;

    size_t consumed = 0;
    long parsed = 0;
    try {
      parsed = std::stol(raw, &consumed, 10);
    } catch (...) {
      throw std::runtime_error(std::string(name) +
                               " must be an integer, got: " + raw);
    }

    if (consumed != raw.size() || parsed < min_value || parsed > max_value) {
      throw std::runtime_error(std::string(name) + " must be in range " +
                               std::to_string(min_value) + ".." +
                               std::to_string(max_value));
    }
    return static_cast<int>(parsed);
  }

  static std::string read_secret_file(const char *name,
                                      const std::string &path) {
    std::ifstream in(path);
    if (!in) {
      throw std::runtime_error(std::string(name) +
                               "_FILE is not readable: " + path);
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    auto value = buffer.str();
    return trim_config_value(value);
  }

  static std::string stun_url() {
    const char *v = std::getenv("TSH_STUN_URL");
    return (v && std::strlen(v) > 0) ? v : "stun:stun.l.google.com:19302";
  }

  static std::string turn_url() {
    const char *v = std::getenv("TSH_TURN_URL");
    return (v && std::strlen(v) > 0) ? v : "";
  }

  static std::string turn_username() {
    const char *v = std::getenv("TSH_TURN_USERNAME");
    return (v && std::strlen(v) > 0) ? v : "";
  }

  static std::string turn_password() {
    const char *v = std::getenv("TSH_TURN_PASSWORD");
    return (v && std::strlen(v) > 0) ? v : "";
  }

  static std::string turn_secret() {
    const char *v = std::getenv("TSH_TURN_SECRET");
    return (v && std::strlen(v) > 0) ? v : "";
  }

  static std::string turn_realm() {
    const char *v = std::getenv("TSH_TURN_REALM");
    return (v && std::strlen(v) > 0) ? v : "";
  }

  static std::string turn_expiry() {
    const char *v = std::getenv("TSH_TURN_EXPIRY");
    return (v && std::strlen(v) > 0) ? v : "";
  }

  // Throw if required secrets are absent so the server never starts
  // with empty credentials.
  void require_server_secrets() const {
    if (api_token.empty())
      throw std::runtime_error("TSH_API_TOKEN is not set. "
                               "Set it before starting the server:\n"
                               "  export TSH_API_TOKEN=your-secret-token");
    if (api_token == "dev-token-1234") {
      // BUG: the shipped development bearer token could start production.
      // FIX: fail closed when the known default token is configured.
      throw std::runtime_error(
          "ERROR: Default dev token in use. Generate a real token.");
    }

    if (zk_secret.size() < 32)
      throw std::runtime_error(
          "TSH_ZK_SECRET is not set or is shorter than 32 bytes. "
          "Generate one with:\n"
          "  export TSH_ZK_SECRET=$(openssl rand -hex 32)");
  }
};

} // namespace tsh
