#pragma once

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace tsh {

struct ServerConfig {
  int server_port = 4444;
  std::string server_bind_addr = "0.0.0.0";
  int http_port = 8080;
  std::string api_bind_addr = "0.0.0.0";
  std::string api_token;
  std::string admin_token;
  std::string viewer_token;
  std::string audit_log_path = "/var/log/tsh/audit.log";
  int risk_threshold = 70;
  int exec_timeout_ms = 5000;
  int tcp_workers = 0;
  int max_tcp_clients = 256;
  int tcp_io_timeout_sec = 30;

  void require_server_secrets() const {
    if (api_token.empty()) {
      throw std::runtime_error("TSH_API_TOKEN is not set");
    }
    if (admin_token.empty()) {
      std::cerr << "[Config] Warning: TSH_ADMIN_TOKEN is not set\n";
    }
    if (viewer_token.empty()) {
      std::cerr << "[Config] Warning: TSH_VIEWER_TOKEN is not set\n";
    }
  }
};

class Config {
public:
  static int read_int(const char *name, int default_value, int min_value,
                      int max_value) {
    const char *raw = std::getenv(name);
    if (raw == nullptr) {
      return default_value;
    }

    try {
      std::string value(raw);
      std::size_t consumed = 0;
      const int parsed = std::stoi(value, &consumed, 10);
      if (consumed != value.size()) {
        return default_value;
      }
      return std::clamp(parsed, min_value, max_value);
    } catch (...) {
      return default_value;
    }
  }

  static std::string read_string(const char *name,
                                 const std::string &default_value) {
    const char *raw = std::getenv(name);
    if (raw == nullptr || raw[0] == '\0') {
      return default_value;
    }
    return raw;
  }

  static bool read_bool(const char *name, bool default_value) {
    const char *raw = std::getenv(name);
    if (raw == nullptr) {
      return default_value;
    }

    std::string value(raw);
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) {
                     return static_cast<char>(std::tolower(c));
                   });

    if (value == "1" || value == "true" || value == "yes") {
      return true;
    }
    if (value == "0" || value == "false" || value == "no") {
      return false;
    }
    return default_value;
  }

  static ServerConfig load_from_env() {
    ServerConfig cfg;
    cfg.server_port = read_int("TSH_PORT", 4444, 1, 65535);
    cfg.server_bind_addr = read_string("TSH_BIND_ADDR", "0.0.0.0");
    cfg.http_port = read_int("TSH_HTTP_PORT", 8080, 1, 65535);
    cfg.api_bind_addr = read_string("TSH_API_BIND_ADDR", "0.0.0.0");
    cfg.api_token = read_string("TSH_API_TOKEN", "");
    cfg.admin_token = read_string("TSH_ADMIN_TOKEN", "");
    cfg.viewer_token = read_string("TSH_VIEWER_TOKEN", "");
    cfg.audit_log_path =
        read_string("TSH_AUDIT_LOG", "/var/log/tsh/audit.log");
    cfg.risk_threshold = read_int("TSH_RISK_THRESHOLD", 70, 0, 100);
    cfg.exec_timeout_ms = read_int("TSH_EXEC_TIMEOUT_MS", 5000, 100, 30000);
    cfg.tcp_workers = read_int("TSH_TCP_WORKERS", 0, 2, 100000);
    if (cfg.tcp_workers == 0) {
      const unsigned int hardware = std::thread::hardware_concurrency();
      cfg.tcp_workers = hardware == 0 ? 2 : static_cast<int>(hardware);
      cfg.tcp_workers = std::clamp(cfg.tcp_workers, 2, 100000);
    }
    cfg.max_tcp_clients = read_int("TSH_MAX_TCP_CLIENTS", 256, 1, 100000);
    cfg.tcp_io_timeout_sec =
        read_int("TSH_TCP_IO_TIMEOUT_SEC", 30, 1, 3600);
    return cfg;
  }
};

} // namespace tsh
