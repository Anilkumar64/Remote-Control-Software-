#pragma once

#include "../common/Parser.h"
#include "../config/AgentBirthConfig.h"
#include "../config/tsh_config.h"
#include "AgentIdentity.h"
#include "AgentEnrollment.h"
#include "ControllerTrust.h"
#include "ExecutionEventBus.h"
#include "HttpCommandExecutor.h"
#include "HttpRateLimiter.h"
#include "Metrics.h"
#include "ShadowRunner.h"
#include "StructuredAuditLogger.h"
#include "Pipeline.h"
#include "ThreadPool.h"
#include "UninstallSequence.h"
#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <openssl/ssl.h>
#include <set>
#include <signal.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tsh {

// Minimal permission enum for internal HttpApi auth checks.
enum class Permission {
  EXECUTE_COMMAND,
  EXECUTE_PIPELINE,
  READ_PROCESS_INFO,
  READ_SYSTEM_METRICS,
  MANAGE_JOBS,
  MANAGE_RESOURCES,
  READ_AUDIT_LOG,
  MANAGE_CLUSTER,
  READ_CLUSTER_STATUS,
  MANAGE_TENANTS,
  ADMIN,
};

// Simple role-based permission check — no external RbacManager needed.
static inline bool role_has_permission(const std::string &role,
                                       Permission perm) {
  if (role == "admin")
    return true;
  if (role == "operator") {
    return perm != Permission::MANAGE_TENANTS && perm != Permission::ADMIN;
  }
  if (role == "viewer") {
    return perm == Permission::READ_SYSTEM_METRICS ||
           perm == Permission::READ_CLUSTER_STATUS ||
           perm == Permission::READ_AUDIT_LOG ||
           perm == Permission::READ_PROCESS_INFO;
  }
  return false;
}

class HttpApi : public std::enable_shared_from_this<HttpApi> {
public:
  struct AuthIdentity {
    bool ok = false;
    bool forbidden = false;
    bool rate_limited = false;
    std::string token;
    std::string role;
    std::string user;
    std::string tenant;
  };

  // Simplified constructor: only the parameters Server.cpp actually passes.
  HttpApi(int p, std::string bind_addr, std::string token, Metrics &metrics,
          ExecutionEventBus *event_bus = nullptr)
      : port_(p), bind_addr_(std::move(bind_addr)),
        expected_token_(std::move(token)), metrics_(metrics),
        started_at_(std::chrono::steady_clock::now()),
        event_bus_(event_bus ? event_bus : &owned_event_bus_) {

    if (expected_token_.empty()) {
      throw std::runtime_error("HttpApi: TSH_API_TOKEN is required");
    }
    admin_token_ = tsh::Config::read_string("TSH_ADMIN_TOKEN", "");
    viewer_token_ = tsh::Config::read_string("TSH_VIEWER_TOKEN", "");
    load_controller_state();
    load_trace_state();
  }

  HttpApi(const HttpApi &) = delete;
  HttpApi &operator=(const HttpApi &) = delete;

  void start() {
    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex_);
    if (running_.load())
      return;
    if (expected_token_.empty()) {
      throw std::runtime_error("HttpApi: TSH_API_TOKEN is required");
    }

    const std::string cert_path = env_value("TSH_TLS_CERT").empty()
                                      ? "certs/server.crt"
                                      : env_value("TSH_TLS_CERT");
    const std::string key_path = env_value("TSH_TLS_KEY").empty()
                                     ? "certs/server.key"
                                     : env_value("TSH_TLS_KEY");
    if (!std::filesystem::exists(cert_path) ||
        !std::filesystem::exists(key_path)) {
      throw std::runtime_error("HttpApi: TLS certificate/key missing. Set "
                               "TSH_TLS_CERT and TSH_TLS_KEY or generate "
                               "certs/server.crt and certs/server.key.");
    }

    SSL_library_init();
    SSL_load_error_strings();
    tls_ctx_ = SSL_CTX_new(TLS_server_method());
    if (!tls_ctx_) {
      throw std::runtime_error("HttpApi: failed to initialize TLS context");
    }
    SSL_CTX_set_min_proto_version(tls_ctx_, TLS1_2_VERSION);
    SSL_CTX_set_options(tls_ctx_, SSL_OP_NO_COMPRESSION);
    SSL_CTX_set_cipher_list(tls_ctx_, "ECDHE-ECDSA-AES256-GCM-SHA384:"
                                      "ECDHE-RSA-AES256-GCM-SHA384:"
                                      "ECDHE-ECDSA-CHACHA20-POLY1305:"
                                      "ECDHE-RSA-CHACHA20-POLY1305");
    SSL_CTX_set_ciphersuites(
        tls_ctx_, "TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256");
    if (SSL_CTX_use_certificate_file(tls_ctx_, cert_path.c_str(),
                                     SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_use_PrivateKey_file(tls_ctx_, key_path.c_str(),
                                    SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(tls_ctx_) != 1) {
      SSL_CTX_free(tls_ctx_);
      tls_ctx_ = nullptr;
      throw std::runtime_error("HttpApi: TLS certificate/key could not be "
                               "loaded or do not match");
    }

    server_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd_ < 0) {
      throw std::runtime_error(std::string("HttpApi: socket() failed: ") +
                               std::strerror(errno));
    }
    int opt = 1;
    if (setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) <
        0) {
      throw std::runtime_error(std::string("HttpApi: setsockopt() failed: ") +
                               std::strerror(errno));
    }

    sockaddr_in address{};
    address.sin_family = AF_INET;
    if (inet_pton(AF_INET, bind_addr_.c_str(), &address.sin_addr) != 1) {
      throw std::runtime_error("HttpApi: invalid bind address " + bind_addr_);
    }
    address.sin_port = htons(port_);

    if (bind(server_fd_, reinterpret_cast<struct sockaddr *>(&address),
             sizeof(address)) < 0) {
      throw std::runtime_error(std::string("HttpApi: bind() failed on port ") +
                               std::to_string(port_) + ": " +
                               std::strerror(errno));
    }
    if (listen(server_fd_, 10) < 0) {
      throw std::runtime_error(std::string("HttpApi: listen() failed: ") +
                               std::strerror(errno));
    }
    const int flags = fcntl(server_fd_, F_GETFL, 0);
    if (flags >= 0) {
      fcntl(server_fd_, F_SETFL, flags | O_NONBLOCK);
    }

    running_.store(true);
    request_pool_ = std::make_unique<ThreadPool>(configured_http_workers());
    api_thread_ = std::thread([this]() { serve_loop(); });
    std::cout << "[API] HTTPS API active on " << bind_addr_ << ":" << port_
              << "\n";
  }

  void stop() {
    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex_);
    running_.store(false);
    if (server_fd_ >= 0) {
      close(server_fd_);
      server_fd_ = -1;
    }
    if (api_thread_.joinable()) {
      api_thread_.join();
    }
    if (request_pool_) {
      request_pool_->shutdown();
      request_pool_.reset();
    }
    if (tls_ctx_) {
      SSL_CTX_free(tls_ctx_);
      tls_ctx_ = nullptr;
    }
  }

  ~HttpApi() { stop(); }

  // ── Connected-client tracking (called from Server.cpp) ───────────────────
  void set_client_connected(const std::string &controller_id,
                            const std::string &ip) {
    std::lock_guard<std::mutex> lock(connected_mutex_);
    connected_clients_[controller_id] = ip;
  }

  void set_client_disconnected(const std::string &controller_id) {
    std::lock_guard<std::mutex> lock(connected_mutex_);
    connected_clients_.erase(controller_id);
  }

  using MutationPostHandler = std::function<std::string(const std::string &, int *)>;
  using MutationStatusProvider = std::function<MutationRuntimeStatus()>;

  void set_mutation_handlers(MutationPostHandler post_handler,
                             MutationStatusProvider status_provider) {
    std::lock_guard<std::mutex> lock(mutation_mutex_);
    mutation_post_handler_ = std::move(post_handler);
    mutation_status_provider_ = std::move(status_provider);
  }

  void clear_mutation_handlers() {
    std::lock_guard<std::mutex> lock(mutation_mutex_);
    mutation_post_handler_ = nullptr;
    mutation_status_provider_ = nullptr;
  }

  void pause_new_connections() noexcept { paused_.store(true); }
  void resume_connections() noexcept { paused_.store(false); }
  std::size_t active_connection_count() const {
    return active_http_connections_.load(std::memory_order_relaxed);
  }

  using HealingHistoryProvider = std::function<std::string()>;

  void set_healing_history_provider(HealingHistoryProvider provider) {
    std::lock_guard<std::mutex> lock(healing_mutex_);
    healing_history_provider_ = std::move(provider);
  }

  void clear_healing_history_provider() {
    std::lock_guard<std::mutex> lock(healing_mutex_);
    healing_history_provider_ = nullptr;
  }

  void set_uninstall_dependencies(std::shared_ptr<StructuredAuditLogger> audit,
                                  std::shared_ptr<AgentEnrollment> enrollment,
                                  std::function<void()> stop_healing,
                                  std::function<void()> stop_mutation) {
    std::lock_guard<std::mutex> lock(uninstall_mutex_);
    uninstall_audit_ = std::move(audit);
    uninstall_enrollment_ = std::move(enrollment);
    stop_healing_for_uninstall_ = std::move(stop_healing);
    stop_mutation_for_uninstall_ = std::move(stop_mutation);
  }

  bool get_sync_ack_for_agent(const std::string &agent_id) {
    std::lock_guard<std::mutex> lock(sync_mutex_);
    const auto it = pending_sync_acks_.find(agent_id);
    if (it == pending_sync_acks_.end() || !it->second)
      return false;
    pending_sync_acks_.erase(it);
    return true;
  }

  bool bearer_token_has_admin_role(const std::string &token) const {
    const AuthIdentity identity = identity_for_token(token);
    return identity.ok && identity.role == "admin";
  }

  void publish_uninstall_progress(const std::string &controller_id,
                                  const std::string &message) {
    ExecutionEvent event;
    event.type = ExecutionEventType::AdminAction;
    event.request_id = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    event.user = controller_id;
    event.worker = AgentIdentity::load_metadata().agent_id;
    event.command = "uninstall";
    event.state = message;
    event.detail = message;
    event.result = "ok";
    event_bus_->publish(std::move(event));
  }

  void stop_healing_for_uninstall() {
    std::function<void()> fn;
    {
      std::lock_guard<std::mutex> lock(uninstall_mutex_);
      fn = stop_healing_for_uninstall_;
    }
    if (fn)
      fn();
  }

  void stop_mutation_for_uninstall() {
    std::function<void()> fn;
    {
      std::lock_guard<std::mutex> lock(uninstall_mutex_);
      fn = stop_mutation_for_uninstall_;
    }
    if (fn)
      fn();
  }

private:
  static std::string url_decode(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
      if (in[i] == '%' && i + 2 < in.size() &&
          std::isxdigit(static_cast<unsigned char>(in[i + 1])) &&
          std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
        out += static_cast<char>(
            std::stoi(std::string{in[i + 1], in[i + 2]}, nullptr, 16));
        i += 2;
      } else if (in[i] == '+') {
        out += ' ';
      } else {
        out += in[i];
      }
    }
    return out;
  }

  static std::string trim_ascii(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
      return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
  }

  static bool ascii_ieq(std::string_view a, std::string_view b) {
    if (a.size() != b.size())
      return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
      if (std::tolower(static_cast<unsigned char>(a[i])) !=
          std::tolower(static_cast<unsigned char>(b[i])))
        return false;
    }
    return true;
  }

  static std::string header_value(const std::string &request,
                                  const std::string &name) {
    const auto header_end = request.find("\r\n\r\n");
    const auto first_line_end = request.find("\r\n");
    if (first_line_end == std::string::npos)
      return {};
    std::size_t start = first_line_end + 2;
    while (start < request.size() &&
           (header_end == std::string::npos || start < header_end)) {
      const auto line_end = request.find("\r\n", start);
      if (line_end == std::string::npos)
        break;
      const auto colon = request.find(':', start);
      if (colon != std::string::npos && colon < line_end) {
        const std::string key = trim_ascii(request.substr(start, colon - start));
        if (ascii_ieq(key, name)) {
          return trim_ascii(request.substr(colon + 1, line_end - colon - 1));
        }
      }
      start = line_end + 2;
    }
    return {};
  }

  static bool constant_time_eq(const std::string &a, const std::string &b) {
    unsigned char a_digest[SHA256_DIGEST_LENGTH];
    unsigned char b_digest[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char *>(a.data()), a.size(),
           a_digest);
    SHA256(reinterpret_cast<const unsigned char *>(b.data()), b.size(),
           b_digest);
    const int digest_diff =
        CRYPTO_memcmp(a_digest, b_digest, SHA256_DIGEST_LENGTH);
    return digest_diff == 0 && a.size() == b.size();
  }

  static std::size_t configured_http_workers() {
    if (const char *value = std::getenv("TSH_HTTP_WORKERS")) {
      try {
        return std::clamp<std::size_t>(std::stoull(value), 4, 256);
      } catch (...) {
      }
    }
    const auto hw = std::thread::hardware_concurrency();
    return std::clamp<std::size_t>(hw == 0 ? 32 : hw * 4, 16, 128);
  }

  static std::string bearer_token(const std::string &request) {
    const auto auth = header_value(request, "Authorization");
    constexpr std::string_view prefix = "Bearer ";
    if (auth.size() < prefix.size() ||
        !ascii_ieq(std::string_view(auth.data(), prefix.size()), prefix)) {
      return "";
    }
    return auth.substr(prefix.size());
  }

  static std::string env_value(const char *name) {
    const char *value = std::getenv(name);
    return value ? std::string(value) : std::string();
  }

  AuthIdentity identity_for_token(const std::string &token) const {
    AuthIdentity identity;
    identity.token = token;
    if (!expected_token_.empty() && constant_time_eq(token, expected_token_)) {
      identity.ok = true;
      identity.role = "operator";
      identity.user = "service";
      identity.tenant = "default";
      return identity;
    }
    if (!admin_token_.empty() && constant_time_eq(token, admin_token_)) {
      identity.ok = true;
      identity.role = "admin";
      identity.user = "admin";
      identity.tenant = "system";
      return identity;
    }
    if (!viewer_token_.empty() && constant_time_eq(token, viewer_token_)) {
      identity.ok = true;
      identity.role = "viewer";
      identity.user = "viewer";
      identity.tenant = "default";
      return identity;
    }
    return identity;
  }

  static std::string permission_name(Permission perm) {
    switch (perm) {
    case Permission::EXECUTE_COMMAND:
      return "EXECUTE_COMMAND";
    case Permission::EXECUTE_PIPELINE:
      return "EXECUTE_PIPELINE";
    case Permission::READ_PROCESS_INFO:
      return "READ_PROCESS_INFO";
    case Permission::READ_SYSTEM_METRICS:
      return "READ_SYSTEM_METRICS";
    case Permission::MANAGE_JOBS:
      return "MANAGE_JOBS";
    case Permission::MANAGE_RESOURCES:
      return "MANAGE_RESOURCES";
    case Permission::READ_AUDIT_LOG:
      return "READ_AUDIT_LOG";
    case Permission::MANAGE_CLUSTER:
      return "MANAGE_CLUSTER";
    case Permission::READ_CLUSTER_STATUS:
      return "READ_CLUSTER_STATUS";
    case Permission::MANAGE_TENANTS:
      return "MANAGE_TENANTS";
    case Permission::ADMIN:
      return "ADMIN";
    }
    return "UNKNOWN";
  }

  static std::string token_hash(const std::string &token) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    EVP_Digest(token.data(), token.size(), digest, &len, EVP_sha256(), nullptr);
    std::ostringstream out;
    for (unsigned int i = 0; i < len; ++i) {
      out << std::hex << std::setw(2) << std::setfill('0')
          << static_cast<int>(digest[i]);
    }
    return out.str();
  }

  void publish_security_event(const AuthIdentity &identity,
                              const std::string &client_ip,
                              const std::string &type,
                              const std::string &action,
                              const std::string &resource,
                              const std::string &detail) {
    ExecutionEvent event;
    event.type = ExecutionEventType::SecurityViolation;
    event.request_id = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    event.user = identity.user.empty() ? "unauthenticated" : identity.user;
    event.tenant = identity.tenant.empty() ? "unknown" : identity.tenant;
    event.client_ip = client_ip;
    event.command = resource;
    event.state = type;
    event.detail = action + ": " + detail;
    event.result = "denied";
    event_bus_->publish(std::move(event));
  }

  AuthIdentity authorize(const std::string &request,
                         const std::string &client_ip, Permission perm,
                         const std::string &resource) {
    AuthIdentity identity;
    const auto token = bearer_token(request);
    identity = identity_for_token(token);
    if (!identity.ok) {
      if (!allow_auth_request(client_ip)) {
        identity.rate_limited = true;
        publish_security_event(identity, client_ip, "RATE_LIMITED",
                               permission_name(perm), resource,
                               "invalid-token rpm exceeded");
        return identity;
      }
      metrics_.increment_auth_failure(client_ip);
      publish_security_event(identity, client_ip, "INVALID_TOKEN",
                             permission_name(perm), resource,
                             "Bearer token rejected");
      return identity;
    }

    if (!role_has_permission(identity.role, perm)) {
      identity.forbidden = true;
      publish_security_event(identity, client_ip, "AUTH_DENIED",
                             permission_name(perm), resource,
                             "role " + identity.role + " lacks permission");
      return identity;
    }
    ExecutionEvent event;
    event.type = ExecutionEventType::Authenticated;
    event.request_id = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    event.user = identity.user;
    event.tenant = identity.tenant;
    event.client_ip = client_ip;
    event.state = "authenticated";
    event.detail =
        "role=" + identity.role + " token_sha256=" + token_hash(identity.token);
    event.result = "ok";

    if (perm == Permission::EXECUTE_COMMAND || perm == Permission::MANAGE_JOBS)
      event_bus_->publish(std::move(event));

    // ADD THIS BLOCK HERE
    {
      const bool is_write = (perm == Permission::EXECUTE_COMMAND ||
                             perm == Permission::EXECUTE_PIPELINE ||
                             perm == Permission::MANAGE_JOBS ||
                             perm == Permission::MANAGE_RESOURCES ||
                             perm == Permission::MANAGE_CLUSTER ||
                             perm == Permission::MANAGE_TENANTS);
      if (is_write) {
        if (!allow_exec_request(identity, client_ip)) {
          identity.ok = false;
          identity.rate_limited = true;
          publish_security_event(identity, client_ip, "RATE_LIMITED",
                                 permission_name(perm), resource,
                                 "write rpm exceeded");
          return identity;
        }
      } else {
        if (!allow_read_request(identity, client_ip)) {
          identity.ok = false;
          identity.rate_limited = true;
          publish_security_event(identity, client_ip, "RATE_LIMITED",
                                 permission_name(perm), resource,
                                 "read rpm exceeded");
          return identity;
        }
      }
    }

    return identity;
  }

  static std::string json_escape(const std::string &value) {
    std::string escaped;
    escaped.reserve(value.size());
    for (unsigned char c : value) {
      if (c == '"')
        escaped += "\\\"";
      else if (c == '\\')
        escaped += "\\\\";
      else if (c == '\n')
        escaped += "\\n";
      else if (c == '\r')
        escaped += "\\r";
      else if (c == '\t')
        escaped += "\\t";
      else if (c < 0x20) {
        std::ostringstream hex;
        hex << "\\u" << std::hex << std::setw(4) << std::setfill('0')
            << static_cast<int>(c);
        escaped += hex.str();
      } else {
        escaped += static_cast<char>(c);
      }
    }
    return escaped;
  }

  static bool unusable_reported_ip(std::string_view ip) {
    while (!ip.empty() && std::isspace(static_cast<unsigned char>(ip.front())))
      ip.remove_prefix(1);
    while (!ip.empty() && std::isspace(static_cast<unsigned char>(ip.back())))
      ip.remove_suffix(1);
    return ip.empty() || ip == "unknown" || ip == "0.0.0.0" || ip == "::";
  }

  std::string mutation_status_json() const {
    MutationRuntimeStatus status;
    {
      std::lock_guard<std::mutex> lock(mutation_mutex_);
      if (mutation_status_provider_)
        status = mutation_status_provider_();
    }
    std::ostringstream out;
    out << "{\"state\":\"" << json_escape(status.state)
        << "\",\"current_mutation_id\":\""
        << json_escape(status.current_mutation_id) << "\",\"rule_id\":\""
        << json_escape(status.rule_id) << "\",\"action\":\""
        << json_escape(status.action) << "\",\"elapsed_seconds\":"
        << status.elapsed_seconds << ",\"window_seconds\":"
        << status.window_seconds << ",\"perf_delta_pct\":"
        << status.perf_delta_pct << "}";
    return out.str();
  }

  std::string receive_mutation(const std::string &request, int *status) {
    MutationPostHandler handler;
    {
      std::lock_guard<std::mutex> lock(mutation_mutex_);
      handler = mutation_post_handler_;
    }
    if (!handler) {
      *status = 503;
      return "{\"error\":\"mutation_unavailable\"}";
    }
    return handler(body_of(request), status);
  }

  std::string healing_history_json() const {
    std::lock_guard<std::mutex> lock(healing_mutex_);
    if (!healing_history_provider_)
      return "[]";
    return healing_history_provider_();
  }

  static std::string body_of(const std::string &request) {
    const auto pos = request.find("\r\n\r\n");
    if (pos == std::string::npos)
      return "";
    return request.substr(pos + 4);
  }

  static std::string form_value(const std::string &body,
                                const std::string &key) {
    std::string needle = key + "=";
    size_t start = 0;
    while (start <= body.size()) {
      const auto end = body.find('&', start);
      const auto part = body.substr(
          start, end == std::string::npos ? std::string::npos : end - start);
      if (part.rfind(needle, 0) == 0) {
        return url_decode(part.substr(needle.size()));
      }
      if (end == std::string::npos)
        break;
      start = end + 1;
    }
    return "";
  }

  static std::string query_value(const std::string &request,
                                 const std::string &key) {
    const auto line_end = request.find("\r\n");
    const auto first_line = request.substr(0, line_end);
    const auto q = first_line.find('?');
    if (q == std::string::npos)
      return "";
    const auto space = first_line.find(' ', q);
    const auto query = first_line.substr(
        q + 1, space == std::string::npos ? std::string::npos : space - q - 1);
    return form_value(query, key);
  }

  static std::string json_string_field(const std::string &body,
                                       const std::string &key) {
    const std::string needle = "\"" + key + "\"";
    const auto key_pos = body.find(needle);
    if (key_pos == std::string::npos)
      return {};
    const auto colon = body.find(':', key_pos + needle.size());
    if (colon == std::string::npos)
      return {};
    const auto quote = body.find('"', colon + 1);
    if (quote == std::string::npos)
      return {};
    std::string out;
    bool escaped = false;
    for (std::size_t i = quote + 1; i < body.size(); ++i) {
      const char c = body[i];
      if (escaped) {
        switch (c) {
        case '"':
        case '\\':
        case '/':
          out += c;
          break;
        case 'b':
          out += '\b';
          break;
        case 'f':
          out += '\f';
          break;
        case 'n':
          out += '\n';
          break;
        case 'r':
          out += '\r';
          break;
        case 't':
          out += '\t';
          break;
        default:
          out += c;
          break;
        }
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '"') {
        return out;
      } else {
        out += c;
      }
    }
    return {};
  }

  static double json_number_field(const std::string &body,
                                  const std::string &key, double fallback) {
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
    const auto end = body.find_first_not_of("0123456789.eE+-", start);
    try {
      return std::stod(body.substr(start, end - start));
    } catch (...) {
      return fallback;
    }
  }

  static int count_json_array_objects(const std::string &body,
                                      const std::string &key) {
    const std::string needle = "\"" + key + "\"";
    const auto key_pos = body.find(needle);
    if (key_pos == std::string::npos)
      return 0;
    const auto open = body.find('[', key_pos + needle.size());
    if (open == std::string::npos)
      return 0;
    int depth = 0;
    int count = 0;
    bool in_string = false;
    bool escaped = false;
    for (std::size_t i = open + 1; i < body.size(); ++i) {
      const char c = body[i];
      if (in_string) {
        if (escaped)
          escaped = false;
        else if (c == '\\')
          escaped = true;
        else if (c == '"')
          in_string = false;
        continue;
      }
      if (c == '"') {
        in_string = true;
      } else if (c == '{') {
        if (depth == 0)
          ++count;
        ++depth;
      } else if (c == '}') {
        depth = std::max(0, depth - 1);
      } else if (c == ']' && depth == 0) {
        break;
      }
    }
    return count;
  }

  static std::string json_array_field_raw(const std::string &body,
                                          const std::string &key) {
    const std::string needle = "\"" + key + "\"";
    const auto key_pos = body.find(needle);
    if (key_pos == std::string::npos)
      return {};
    const auto colon = body.find(':', key_pos + needle.size());
    if (colon == std::string::npos)
      return {};
    const auto open = body.find('[', colon + 1);
    if (open == std::string::npos)
      return {};
    int depth = 0;
    bool in_string = false;
    bool escaped = false;
    for (std::size_t i = open; i < body.size(); ++i) {
      const char c = body[i];
      if (in_string) {
        if (escaped)
          escaped = false;
        else if (c == '\\')
          escaped = true;
        else if (c == '"')
          in_string = false;
        continue;
      }
      if (c == '"') {
        in_string = true;
      } else if (c == '[') {
        ++depth;
      } else if (c == ']') {
        --depth;
        if (depth == 0)
          return body.substr(open, i - open + 1);
      }
    }
    return {};
  }

  static std::string safe_json_array_or_empty(const std::string &value) {
    if (value.size() < 2 || value.front() != '[' || value.back() != ']')
      return "[]";
    return value;
  }

  static std::string human_duration(int64_t minutes) {
    const int64_t days = minutes / (24 * 60);
    const int64_t hours = (minutes % (24 * 60)) / 60;
    const int64_t mins = minutes % 60;
    std::ostringstream out;
    if (days > 0)
      out << days << (days == 1 ? " day " : " days ");
    if (hours > 0 || days > 0)
      out << hours << (hours == 1 ? " hour" : " hours");
    if (days == 0 && hours == 0)
      out << mins << (mins == 1 ? " minute" : " minutes");
    return out.str();
  }

  static void append_sync_log(const std::string &agent_id,
                              const std::string &summary) {
    std::ofstream out(controller_sync_log_path(), std::ios::app);
    if (!out)
      return;
    out << ExecutionEventBus::now_iso8601() << " agent=" << agent_id << ' '
        << summary << '\n';
  }

  static bool safe_registry_id(const std::string &value) {
    if (value.empty() || value.size() > 128)
      return false;
    for (unsigned char c : value) {
      if (!(std::isalnum(c) || c == '-' || c == '_' || c == '.'))
        return false;
    }
    return true;
  }

  static bool controller_api_mode() {
    return tsh::Config::read_bool("TSH_CONTROLLER_API_MODE", false);
  }

  static bool target_is_local_agent(const std::string &target) {
    if (target.empty() || target == "local")
      return true;
    const AgentMetadata metadata = AgentIdentity::load_metadata();
    if (!metadata.agent_id.empty() && target == metadata.agent_id)
      return true;
    const std::string birth_name = tsh::birth::AGENT_DISPLAY_NAME;
    return !birth_name.empty() && target == birth_name;
  }

  static std::string normalized_local_agent_id(const std::string &target) {
    if (!target.empty() && target != "local")
      return target;
    const std::string birth_name = tsh::birth::AGENT_DISPLAY_NAME;
    if (!birth_name.empty())
      return birth_name;
    const AgentMetadata metadata = AgentIdentity::load_metadata();
    if (!metadata.agent_id.empty())
      return metadata.agent_id;
    return "local";
  }

  static std::string state_field_escape(const std::string &value) {
    std::ostringstream out;
    for (unsigned char c : value) {
      if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == ' ') {
        out << static_cast<char>(c);
      } else {
        out << '%' << std::uppercase << std::hex << std::setw(2)
            << std::setfill('0') << static_cast<int>(c) << std::nouppercase
            << std::dec;
      }
    }
    return out.str();
  }

  static std::string state_field_unescape(std::string_view in) {
    std::string out;
    for (std::size_t i = 0; i < in.size(); ++i) {
      if (in[i] == '%' && i + 2 < in.size() &&
          std::isxdigit(static_cast<unsigned char>(in[i + 1])) &&
          std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
        out += static_cast<char>(
            std::stoi(std::string{in[i + 1], in[i + 2]}, nullptr, 16));
        i += 2;
      } else {
        out += static_cast<char>(in[i]);
      }
    }
    return out;
  }

  std::string extract_command(const std::string &request) const {
    const size_t q_start = request.find("command=");
    if (q_start != std::string::npos &&
        request.substr(0, request.find("\r\n")).find('?') !=
            std::string::npos) {
      std::string raw = request.substr(q_start + 8);
      const size_t q_end = raw.find_first_of(" &\r\n");
      if (q_end != std::string::npos)
        raw = raw.substr(0, q_end);
      return url_decode(raw);
    }
    return form_value(body_of(request), "command");
  }

  std::string extract_agent_target(const std::string &request) const {
    const size_t q_start = request.find("agent_id=");
    if (q_start != std::string::npos &&
        request.substr(0, request.find("\r\n")).find('?') !=
            std::string::npos) {
      std::string raw = request.substr(q_start + 9);
      const size_t q_end = raw.find_first_of(" &\r\n");
      if (q_end != std::string::npos)
        raw = raw.substr(0, q_end);
      return url_decode(raw);
    }
    return form_value(body_of(request), "agent_id");
  }

  void send_http_response(
      SSL *ssl, int client_fd, int status, const std::string &body,
      const std::string &content_type = "application/json") const {
    std::string reason = "OK";
    if (status == 401)
      reason = "Unauthorized";
    if (status == 400)
      reason = "Bad Request";
    if (status == 403)
      reason = "Forbidden";
    if (status == 404)
      reason = "Not Found";
    if (status == 413)
      reason = "Request Entity Too Large";
    if (status == 429)
      reason = "Too Many Requests";
    if (status == 501)
      reason = "Not Implemented";
    if (status == 503)
      reason = "Service Unavailable";
    if (status == 500)
      reason = "Internal Server Error";

    std::ostringstream response;
    response << "HTTP/1.1 " << status << " " << reason << "\r\n"
             << "Content-Type: " << content_type << "\r\n"
             << "Content-Length: " << body.size() << "\r\n";
    if (status == 401)
      response << "WWW-Authenticate: Bearer\r\n";
    if (status == 429)
      response << "Retry-After: 60\r\n";
    // Security headers — applied to every response, no exceptions.
    response
        << "Strict-Transport-Security: max-age=31536000; includeSubDomains\r\n";
    response << "X-Content-Type-Options: nosniff\r\n";
    response << "X-Frame-Options: DENY\r\n";
    response << "Cache-Control: no-store\r\n";
    response << "Content-Security-Policy: default-src 'none'\r\n";
    response << "X-TSH-Version: 3.0.0\r\n";
    response << "Connection: close\r\n";
    response << "\r\n" << body;

    const auto text = response.str();
    const char *data = text.data();
    std::size_t remaining = text.size();
    while (remaining > 0) {
      ssize_t n = -1;
      if (ssl) {
        n = SSL_write(ssl, data, static_cast<int>(remaining));
        if (n <= 0) { // FIX: OpenSSL writes can be transiently blocked.
          const int ssl_err = SSL_get_error(ssl, static_cast<int>(n)); // FIX: distinguish retryable TLS state.
          if (ssl_err == SSL_ERROR_WANT_READ || ssl_err == SSL_ERROR_WANT_WRITE) // FIX: do not truncate HTTP responses.
            continue; // FIX: retry until the whole response is written.
        }
      } else {
#if defined(MSG_NOSIGNAL)
        n = send(client_fd, data, remaining, MSG_NOSIGNAL);
#else
        n = send(client_fd, data, remaining, 0);
#endif
      }
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        break;
      data += n;
      remaining -= static_cast<std::size_t>(n);
    }
  }

  struct WorkerTelemetry {
    double cpu_usage = 0.0;
    double ram_usage = 0.0;
    int active_jobs = 0;
    std::string running_command;
    double health_score = 100.0;
  };

  struct EnrollmentTicket {
    std::string agent_id;
    std::string agent_name;
    std::string token_sha256;
    std::string expires_at;
    std::string permissions;
    std::string created_at;
  };

  struct AgentRecord {
    std::string agent_id;
    std::string agent_name;
    std::string hostname;
    std::string agent_ip;
    std::string os;
    std::string arch;
    std::string kernel;
    std::string version;
    std::string service_status;
    std::string security_state;
    std::string permissions;
    std::string status = "awaiting_install";
    std::string trust_state = "token_issued";
    std::string last_seen;
    std::string fingerprint;
    double cpu_percent = 0.0;
    double mem_percent = 0.0;
    unsigned long long disk_total_bytes = 0;
    unsigned long long disk_used_bytes = 0;
    std::string public_ip;
    uint16_t public_port = 0;
    uint16_t public_tcp_port = 4444;
    uint16_t public_udp_port = 0;
    bool stun_discovered = false;
    std::string stun_server;
    std::string turn_server;
    std::string turn_username;
    std::string turn_password;
    bool turn_password_configured = false;
    std::string nat_traversal_risk = "none";
    int connect_attempt = 0;   // anxiety counter from agent
    std::string install_event; // "install_started" | "install_complete" | ""
    std::string install_event_time; // ISO8601 timestamp of last install event
    int mtls_port = 4444;
    int cpu_cores = 0;
    int ram_mb = 0;
    int disk_gb = 0;
    std::string timezone;
    std::string installed_at;
    std::string created_at;
    std::string mutation_history = "[]";
    std::string mutation_history_json = "[]";
    std::string healing_history = "[]";
    std::string healing_history_json = "[]";
  };

  struct TraceRecord {
    std::string job_id;
    std::string command;
    std::string user;
    std::string tenant;
    std::string worker;
    std::string start_time;
    std::string end_time;
    long long duration_ms = 0;
    int exit_code = 0;
    std::vector<ExecutionEvent> events;
  };

  static double read_cpu_usage() {
    double loadavg = 0.0;
    if (getloadavg(&loadavg, 1) != 1)
      return 0.0;
    const long cpu_count = std::max(1L, sysconf(_SC_NPROCESSORS_ONLN));
    return std::min(100.0, (loadavg / static_cast<double>(cpu_count)) * 100.0);
  }

  static double read_ram_usage() {
    std::ifstream meminfo("/proc/meminfo");
    std::string key;
    long long value = 0;
    std::string unit;
    long long total_kb = 0;
    long long available_kb = 0;
    while (meminfo >> key >> value >> unit) {
      if (key == "MemTotal:")
        total_kb = value;
      else if (key == "MemAvailable:")
        available_kb = value;
    }
    if (total_kb <= 0)
      return 0.0;
    const auto used_kb = std::max(0LL, total_kb - available_kb);
    return (static_cast<double>(used_kb) / static_cast<double>(total_kb)) *
           100.0;
  }

  static WorkerTelemetry
  worker_telemetry(const std::vector<ExecutionEvent> &events,
                   const std::string &worker_id) {
    WorkerTelemetry telemetry;
    telemetry.cpu_usage = read_cpu_usage();
    telemetry.ram_usage = read_ram_usage();

    std::set<std::string> active;
    std::string latest_running_command;
    for (const auto &event : events) {
      if (event.worker != worker_id)
        continue;
      if (event.type == ExecutionEventType::ExecutionStarted) {
        active.insert(event.request_id);
        latest_running_command = event.command;
      } else if (event.type == ExecutionEventType::ExecutionCompleted ||
                 event.type == ExecutionEventType::ExecutionFailed ||
                 event.type == ExecutionEventType::SecurityViolation) {
        active.erase(event.request_id);
      }
    }
    telemetry.active_jobs = static_cast<int>(active.size());
    telemetry.running_command = active.empty() ? "" : latest_running_command;

    const double pressure = (telemetry.cpu_usage * 0.45) +
                            (telemetry.ram_usage * 0.45) +
                            (std::min(10, telemetry.active_jobs) * 1.0);
    telemetry.health_score = std::clamp(100.0 - pressure, 0.0, 100.0);
    return telemetry;
  }

  int configured_rate_limit_rpm() const {
    if (const char *raw = std::getenv("TSH_RATE_LIMIT_RPM")) {
      try {
        return std::max(1, std::stoi(raw));
      } catch (...) {
      }
    }
    return 60;
  }

  int configured_read_rate_limit_rpm() const {
    if (const char *raw = std::getenv("TSH_READ_RATE_LIMIT_RPM")) {
      try {
        return std::max(1, std::stoi(raw));
      } catch (...) {
      }
    }
    return 900;
  }

  int configured_auth_rate_limit_rpm() const {
    if (const char *raw = std::getenv("TSH_AUTH_RATE_LIMIT_RPM")) {
      try {
        return std::max(1, std::stoi(raw));
      } catch (...) {
      }
    }
    return 120;
  }

  bool allow_auth_request(const std::string &client_ip) {
    return rate_limiter_.allow({"auth:ip:" + client_ip},
                               configured_auth_rate_limit_rpm());
  }

  bool allow_exec_request(const AuthIdentity &identity,
                          const std::string &client_ip) {
    std::vector<std::string> keys{"write:ip:" + client_ip};
    if (!identity.token.empty())
      keys.push_back("write:token:" + token_hash(identity.token));
    return rate_limiter_.allow(keys, configured_rate_limit_rpm());
  }

  bool allow_read_request(const AuthIdentity &identity,
                          const std::string &client_ip) {
    std::vector<std::string> keys{"read:ip:" + client_ip};
    if (!identity.token.empty())
      keys.push_back("read:token:" + token_hash(identity.token));
    return rate_limiter_.allow(keys, configured_read_rate_limit_rpm());
  }

  static bool http_exec_enabled_for(const AuthIdentity &identity) {
    if (tsh::Config::read_bool("TSH_DISABLE_HTTP_EXEC", false)) {
      return false;
    }
    if (identity.role == "admin") {
      return true;
    }
    if (identity.role == "operator") {
      return true;
    }
    const char *enabled = std::getenv("TSH_ENABLE_HTTP_EXEC");
    return enabled && std::string(enabled) == "1";
  }

  std::string events_json(const std::string &request) const {
    std::uint64_t since = 0;
    try {
      const auto raw = query_value(request, "since_sequence");
      if (!raw.empty())
        since = std::stoull(raw);
    } catch (...) {
      since = 0;
    }
    const std::uint64_t oldest = event_bus_->oldest_sequence();
    const bool events_lost = oldest > 0 && since + 1 < oldest;
    const auto events = event_bus_->snapshot_since(since, 1000);
    std::ostringstream json;
    json << "{\"events\":[";
    bool first = true;
    for (const auto &event : events) {
      if (!first)
        json << ',';
      first = false;
      json << "{\"sequence\":" << event.sequence << ",\"timestamp\":\""
           << json_escape(ExecutionEventBus::format_timestamp(event.timestamp))
           << "\",\"type\":\""
           << ExecutionEventBus::type_name(event.type) << "\",\"request_id\":\""
           << json_escape(event.request_id) << "\",\"user\":\""
           << json_escape(event.user) << "\",\"tenant\":\""
           << json_escape(event.tenant) << "\",\"client_ip\":\""
           << json_escape(event.client_ip) << "\",\"command\":\""
           << json_escape(event.command) << "\",\"worker\":\""
           << json_escape(event.worker) << "\",\"state\":\""
           << json_escape(event.state) << "\",\"detail\":\""
           << json_escape(event.detail) << "\",\"result\":\""
           << json_escape(event.result)
           << "\",\"duration_ms\":" << event.duration_ms << "}";
    }
    const std::uint64_t next_sequence =
        events.empty() ? event_bus_->latest_sequence() : events.back().sequence + 1;
    json << "],\"next_sequence\":" << next_sequence
         << ",\"events_lost\":" << (events_lost ? "true" : "false")
         << ",\"workers\":[";

    // Single local-worker entry with live CPU/RAM telemetry.
    const WorkerTelemetry telem = worker_telemetry(events, "local-worker");
    json << "{\"node_id\":\"local-worker\",\"online\":true"
         << ",\"cpu_usage\":" << telem.cpu_usage
         << ",\"ram_usage\":" << telem.ram_usage
         << ",\"active_jobs\":" << telem.active_jobs << ",\"last_heartbeat\":\""
         << json_escape(ExecutionEventBus::now_iso8601())
         << "\",\"running_command\":\"" << json_escape(telem.running_command)
         << "\",\"health_score\":" << telem.health_score << "}";

    json << "],"
         << "\"active_http_requests\":" << metrics_.active_connections()
         << ",\"api_requests_total\":" << metrics_.requests_total()
         << ",\"queue_depth\":" << http_queue_depth()
         << ",\"event_bus_size_current\":" << event_bus_->size()
         << ",\"event_bus_evictions_total\":" << event_bus_->evictions() << "}";
    return json.str();
  }

  std::string workers_json() const {
    const auto events = event_bus_->snapshot();
    const WorkerTelemetry telem = worker_telemetry(events, "local-worker");
    std::ostringstream json;
    json << "{\"workers\":[{\"node_id\":\"local-worker\",\"online\":true"
         << ",\"cpu_usage\":" << telem.cpu_usage
         << ",\"ram_usage\":" << telem.ram_usage
         << ",\"active_jobs\":" << telem.active_jobs << ",\"last_heartbeat\":\""
         << json_escape(ExecutionEventBus::now_iso8601())
         << "\",\"running_command\":\"" << json_escape(telem.running_command)
         << "\",\"health_score\":" << telem.health_score << "}]}";
    return json.str();
  }

  std::string tenants_json() const {
    std::set<std::string> tenants{"default"};
    {
      std::lock_guard<std::mutex> lock(agent_registry_mutex_);
      for (const auto &kv : agent_registry_) {
        (void)kv;
        tenants.insert("default");
      }
    }
    if (!admin_token_.empty())
      tenants.insert("system");

    std::ostringstream json;
    json << "{\"tenants\":[";
    bool first = true;
    for (const auto &tenant : tenants) {
      if (!first)
        json << ',';
      first = false;
      json << "{\"tenant_id\":\"" << json_escape(tenant) << "\",\"name\":\""
           << json_escape(tenant) << "\"}";
    }
    json << "]}";
    return json.str();
  }

  std::string security_events_json() const {
    const auto events = event_bus_->snapshot_since(0, 1000);
    std::ostringstream json;
    json << "{\"events\":[";
    bool first = true;
    for (const auto &event : events) {
      if (event.type != ExecutionEventType::SecurityViolation)
        continue;
      if (!first)
        json << ',';
      first = false;
      json << "{\"sequence\":" << event.sequence << ",\"timestamp\":\""
           << json_escape(ExecutionEventBus::format_timestamp(event.timestamp))
           << "\",\"type\":\""
           << json_escape(event.state) << "\",\"user\":\""
           << json_escape(event.user) << "\",\"tenant\":\""
           << json_escape(event.tenant) << "\",\"ip\":\""
           << json_escape(event.client_ip) << "\",\"resource\":\""
           << json_escape(event.command) << "\",\"detail\":\""
           << json_escape(event.detail) << "\"}";
    }
    json << "]}";
    return json.str();
  }

  // ── NEW: /control/sysinfo ─────────────────────────────────────────────────
  std::string sysinfo_json() const {
    const auto meta = tsh::AgentIdentity::load_metadata();

    // hostname
    std::string hostname;
    {
      std::ifstream f("/proc/sys/kernel/hostname");
      std::getline(f, hostname);
    }

    // kernel version (first line of /proc/version)
    std::string kernel;
    {
      std::ifstream f("/proc/version");
      std::getline(f, kernel);
    }

    // uptime in seconds
    double uptime_s = 0.0;
    {
      std::ifstream f("/proc/uptime");
      f >> uptime_s;
    }

    // load averages
    double l1 = 0.0, l5 = 0.0, l15 = 0.0;
    {
      std::ifstream f("/proc/loadavg");
      f >> l1 >> l5 >> l15;
    }

    // cpu model + core count
    std::string cpu_model;
    int cpu_cores = 0;
    {
      std::ifstream f("/proc/cpuinfo");
      std::string line;
      while (std::getline(f, line)) {
        if (cpu_model.empty() && line.rfind("model name", 0) == 0) {
          const auto p = line.find(':');
          if (p != std::string::npos)
            cpu_model = line.substr(p + 2);
        }
        if (line.rfind("processor", 0) == 0)
          ++cpu_cores;
      }
    }

    // memory
    long long mem_total = 0, mem_avail = 0;
    {
      std::ifstream f("/proc/meminfo");
      std::string key, unit;
      long long val = 0;
      while (f >> key >> val >> unit) {
        if (key == "MemTotal:")
          mem_total = val;
        else if (key == "MemAvailable:")
          mem_avail = val;
      }
    }
    const long long mem_used = std::max(0LL, mem_total - mem_avail);

    // disks — iterate /proc/mounts, only /dev/* entries, use statvfs
    std::string disks_arr;
    {
      std::ifstream f("/proc/mounts");
      std::string line;
      bool first = true;
      while (std::getline(f, line)) {
        std::istringstream ss(line);
        std::string dev, mount;
        ss >> dev >> mount;
        if (dev.rfind("/dev/", 0) != 0)
          continue;
        struct statvfs vfs{};
        if (statvfs(mount.c_str(), &vfs) != 0)
          continue;
        const unsigned long long bs = vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize;
        const unsigned long long total =
            static_cast<unsigned long long>(vfs.f_blocks) * bs;
        const unsigned long long free_b =
            static_cast<unsigned long long>(vfs.f_bfree) * bs;
        if (total == 0)
          continue;
        const unsigned long long used = total > free_b ? total - free_b : 0;
        const double pct =
            100.0 * static_cast<double>(used) / static_cast<double>(total);
        if (!first)
          disks_arr += ',';
        first = false;
        std::ostringstream d;
        d << "{\"mount\":\"" << json_escape(mount) << "\""
          << ",\"used_gb\":" << static_cast<double>(used) / 1e9
          << ",\"total_gb\":" << static_cast<double>(total) / 1e9
          << ",\"pct\":" << pct << "}";
        disks_arr += d.str();
      }
    }

    // network — /proc/net/dev, skip loopback
    std::string ifaces_arr;
    {
      std::ifstream f("/proc/net/dev");
      std::string line;
      std::getline(f, line); // header line 1
      std::getline(f, line); // header line 2
      bool first = true;
      while (std::getline(f, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos)
          continue;
        std::string iface = line.substr(0, colon);
        // trim whitespace
        const auto ns = iface.find_first_not_of(" \t");
        if (ns != std::string::npos)
          iface = iface.substr(ns);
        if (iface == "lo")
          continue;
        std::istringstream ss(line.substr(colon + 1));
        unsigned long long rx = 0, tx = 0, dummy = 0;
        // /proc/net/dev columns: rx_bytes rx_packets rx_errs rx_drop rx_fifo
        //   rx_frame rx_compressed rx_multicast | tx_bytes ...
        ss >> rx >> dummy >> dummy >> dummy >> dummy >> dummy >> dummy >>
            dummy >> tx;
        if (!first)
          ifaces_arr += ',';
        first = false;
        std::ostringstream i;
        i << "{\"name\":\"" << json_escape(iface) << "\""
          << ",\"rx_bytes\":" << rx << ",\"tx_bytes\":" << tx << "}";
        ifaces_arr += i.str();
      }
    }

    std::ostringstream json;
    json << "{\"agent_id\":\"" << json_escape(meta.agent_id) << "\""
         << ",\"agent_name\":\"" << json_escape(meta.agent_name) << "\""
         << ",\"hostname\":\"" << json_escape(hostname) << "\""
         << ",\"kernel\":\"" << json_escape(kernel) << "\""
         << ",\"uptime_s\":" << static_cast<long long>(uptime_s)
         << ",\"load_1\":" << l1 << ",\"load_5\":" << l5
         << ",\"load_15\":" << l15 << ",\"cpu_model\":\""
         << json_escape(cpu_model) << "\""
         << ",\"cpu_cores\":" << cpu_cores << ",\"mem_total_kb\":" << mem_total
         << ",\"mem_used_kb\":" << mem_used
         << ",\"mem_available_kb\":" << mem_avail << ",\"disks\":[" << disks_arr
         << "]"
         << ",\"interfaces\":[" << ifaces_arr << "]}";
    return json.str();
  }

  std::string agent_info_json() const {
    return tsh::AgentIdentity::format_json(tsh::AgentIdentity::load_metadata());
  }

  std::string audit_log_json() const {
    const std::string path = env_value("TSH_AUDIT_LOG").empty()
                                 ? "/var/log/tsh/tsh_security_audit.log"
                                 : env_value("TSH_AUDIT_LOG");
    std::ifstream in(path);
    std::ostringstream json;
    json << "{\"entries\":[";
    bool first = true;
    std::size_t emitted = 0;
    std::string line;
    while (std::getline(in, line) && emitted < 1000) {
      const auto first_non_ws = line.find_first_not_of(" \t\r\n");
      const auto last_non_ws = line.find_last_not_of(" \t\r\n");
      if (first_non_ws == std::string::npos || last_non_ws == std::string::npos)
        continue;
      line = line.substr(first_non_ws, last_non_ws - first_non_ws + 1);
      if (line.empty() || line.front() != '{' || line.back() != '}')
        continue;
      if (!first)
        json << ',';
      first = false;
      json << line;
      ++emitted;
    }
    json << "]}";
    return json.str();
  }

  // ── NEW: /control/connected ───────────────────────────────────────────────
  std::string connected_json() const {
    std::lock_guard<std::mutex> lock(connected_mutex_);
    std::string arr;
    bool first = true;
    for (const auto &kv : connected_clients_) {
      if (!first)
        arr += ',';
      first = false;
      arr += "{\"controller_id\":\"" + json_escape(kv.first) +
             "\",\"client_ip\":\"" + json_escape(kv.second) + "\"}";
    }
    return "{\"clients\":[" + arr + "]}";
  }

  static std::filesystem::path controller_state_dir() {
    const char *home = std::getenv("HOME");
    if (!home)
      home = "/tmp";
    auto dir = std::filesystem::path(home) / ".tsh";
    std::filesystem::create_directories(dir);
    return dir;
  }

  static std::filesystem::path enrollment_tickets_path() {
    return controller_state_dir() / "controller_enrollment_tokens.tsv";
  }

  static std::filesystem::path agent_registry_path() {
    return controller_state_dir() / "controller_agents.tsv";
  }

  static std::filesystem::path trace_state_path() {
    return controller_state_dir() / "controller_exec_traces.tsv";
  }

  static std::filesystem::path controller_sync_log_path() {
    const char *home = std::getenv("HOME");
    if (!home)
      home = "/tmp";
    auto dir = std::filesystem::path(home) / ".tsh-controller";
    std::filesystem::create_directories(dir);
    return dir / "sync_log.txt";
  }

  static std::vector<std::string> split_state_line(const std::string &line) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= line.size()) {
      const auto end = line.find('|', start);
      parts.push_back(state_field_unescape(line.substr(
          start, end == std::string::npos ? std::string::npos : end - start)));
      if (end == std::string::npos)
        break;
      start = end + 1;
    }
    return parts;
  }

  void load_controller_state() {
    std::lock_guard<std::mutex> lock(agent_registry_mutex_);
    enrollment_tickets_.clear();
    agent_registry_.clear();

    {
      std::ifstream in(enrollment_tickets_path());
      std::string line;
      while (std::getline(in, line)) {
        const auto p = split_state_line(line);
        if (p.size() < 6 || p[0].empty())
          continue;
        EnrollmentTicket t;
        t.agent_id = p[0];
        t.agent_name = p[1];
        t.token_sha256 = p[2];
        t.expires_at = p[3];
        t.permissions = p[4];
        t.created_at = p[5];
        enrollment_tickets_[t.agent_id] = std::move(t);
      }
    }

    {
      std::ifstream in(agent_registry_path());
      std::string line;
      while (std::getline(in, line)) {
        const auto p = split_state_line(line);
        if (p.size() < 17 || p[0].empty())
          continue;
        AgentRecord a;
        a.agent_id = p[0];
        a.agent_name = p[1];
        a.hostname = p[2];
        a.agent_ip = p[3];
        a.os = p[4];
        a.version = p[5];
        a.service_status = p[6];
        a.security_state = p[7];
        a.permissions = p[8];
        a.status = p[9];
        a.trust_state = p[10];
        a.last_seen = p[11];
        a.fingerprint = p[12];
        try {
          a.cpu_percent = std::stod(p[13]);
          a.mem_percent = std::stod(p[14]);
          a.disk_total_bytes = std::stoull(p[15]);
          a.connect_attempt = std::stoi(p[16]);
          if (p.size() > 17)
            a.install_event = p[17];
          if (p.size() > 18)
            a.install_event_time = p[18];
          if (p.size() > 19)
            a.mtls_port = std::stoi(p[19]);
          if (p.size() > 20)
            a.arch = p[20];
          if (p.size() > 21)
            a.kernel = p[21];
          if (p.size() > 22)
            a.cpu_cores = std::stoi(p[22]);
          if (p.size() > 23)
            a.ram_mb = std::stoi(p[23]);
          if (p.size() > 24)
            a.disk_gb = std::stoi(p[24]);
          if (p.size() > 25)
            a.timezone = p[25];
          if (p.size() > 26)
            a.installed_at = p[26];
          if (p.size() > 27)
            a.created_at = p[27];
          if (p.size() > 28)
            a.disk_used_bytes = std::stoull(p[28]);
          if (p.size() > 29)
            a.public_ip = p[29];
          if (p.size() > 30)
            a.public_port = static_cast<uint16_t>(std::stoi(p[30]));
          a.public_tcp_port = a.public_port == 0 ? 4444 : a.public_port;
          if (p.size() > 31)
            a.stun_discovered = p[31] == "true";
          if (p.size() > 32)
            a.stun_server = p[32];
          if (p.size() > 33)
            a.turn_server = p[33];
          if (p.size() > 34)
            a.public_tcp_port = static_cast<uint16_t>(std::stoi(p[34]));
          if (p.size() > 35)
            a.public_udp_port = static_cast<uint16_t>(std::stoi(p[35]));
          if (p.size() > 36)
            a.turn_username = p[36];
          if (p.size() > 37)
            a.turn_password = p[37];
          a.turn_password_configured = !a.turn_password.empty();
          if (p.size() > 38)
            a.nat_traversal_risk = p[38];
          if (p.size() > 39)
            a.mutation_history = safe_json_array_or_empty(p[39]);
          if (p.size() > 40)
            a.mutation_history_json = safe_json_array_or_empty(p[40]);
          if (p.size() > 41)
            a.healing_history = safe_json_array_or_empty(p[41]);
          if (p.size() > 42)
            a.healing_history_json = safe_json_array_or_empty(p[42]);
          if (p.size() > 43)
            a.turn_password_configured = p[43] == "true";
        } catch (...) {
        }
        agent_registry_[a.agent_id] = std::move(a);
      }
    }
  }

  void load_trace_state() {
    std::lock_guard<std::mutex> lock(traces_mutex_);
    traces_.clear();
    std::ifstream in(trace_state_path());
    std::string line;
    while (std::getline(in, line)) {
      const auto p = split_state_line(line);
      if (p.size() < 8 || p[0].empty())
        continue;
      TraceRecord trace;
      trace.job_id = p[0];
      trace.command = p[1];
      trace.user = p[2];
      trace.tenant = p[3];
      trace.worker = p[4];
      trace.start_time = p[5];
      trace.end_time = p[6];
      try {
        trace.duration_ms = std::stoll(p[7]);
        if (p.size() > 8)
          trace.exit_code = std::stoi(p[8]);
      } catch (...) {
        trace.duration_ms = 0;
        trace.exit_code = -1;
      }
      traces_.push_back(std::move(trace));
      if (traces_.size() >= 1000)
        break;
    }
  }

  template <typename Writer>
  static bool write_state_file_atomic(const std::filesystem::path &path,
                                      Writer writer) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    const auto tmp = path.string() + ".tmp";
    {
      std::ofstream out(tmp, std::ios::trunc);
      if (!out) {
        std::cerr << "[HttpApi] failed to open state temp file: " << tmp << "\n";
        return false;
      }
      writer(out);
      out.flush();
      if (!out) {
        std::cerr << "[HttpApi] failed to write state temp file: " << tmp << "\n";
        out.close();
        std::filesystem::remove(tmp, ec);
        return false;
      }
    }
    std::filesystem::permissions(
        tmp,
        std::filesystem::perms::owner_read |
            std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace, ec);
    ec.clear();
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
      std::cerr << "[HttpApi] failed to replace state file " << path << ": "
                << ec.message() << "\n";
      std::filesystem::remove(tmp, ec);
      return false;
    }
    return true;
  }

  void save_traces_locked() const {
    const auto path = trace_state_path();
    write_state_file_atomic(path, [this](std::ostream &out) {
      for (const auto &trace : traces_) {
        out << state_field_escape(trace.job_id) << '|'
            << state_field_escape(trace.command) << '|'
            << state_field_escape(trace.user) << '|'
            << state_field_escape(trace.tenant) << '|'
            << state_field_escape(trace.worker) << '|'
            << state_field_escape(trace.start_time) << '|'
            << state_field_escape(trace.end_time) << '|' << trace.duration_ms
            << '|' << trace.exit_code << '\n';
      }
    });
  }

  void save_enrollment_tickets_locked() const {
    const auto path = enrollment_tickets_path();
    write_state_file_atomic(path, [this](std::ostream &out) {
      for (const auto &kv : enrollment_tickets_) {
        const auto &t = kv.second;
        out << state_field_escape(t.agent_id) << '|'
            << state_field_escape(t.agent_name) << '|'
            << state_field_escape(t.token_sha256) << '|'
            << state_field_escape(t.expires_at) << '|'
            << state_field_escape(t.permissions) << '|'
            << state_field_escape(t.created_at) << '\n';
      }
    });
  }

  void save_agent_registry_locked() const {
    const auto path = agent_registry_path();
    write_state_file_atomic(path, [this](std::ostream &out) {
      for (const auto &kv : agent_registry_) {
        const auto &a = kv.second;
        out << state_field_escape(a.agent_id) << '|'
            << state_field_escape(a.agent_name) << '|'
            << state_field_escape(a.hostname) << '|'
            << state_field_escape(a.agent_ip) << '|' << state_field_escape(a.os)
            << '|' << state_field_escape(a.version) << '|'
            << state_field_escape(a.service_status) << '|'
            << state_field_escape(a.security_state) << '|'
            << state_field_escape(a.permissions) << '|'
            << state_field_escape(a.status) << '|'
            << state_field_escape(a.trust_state) << '|'
            << state_field_escape(a.last_seen) << '|'
            << state_field_escape(a.fingerprint) << '|' << a.cpu_percent << '|'
            << a.mem_percent << '|' << a.disk_total_bytes << '|'
            << a.connect_attempt << '|' << state_field_escape(a.install_event)
            << '|' << state_field_escape(a.install_event_time) << '|'
            << a.mtls_port << '|' << state_field_escape(a.arch) << '|'
            << state_field_escape(a.kernel) << '|' << a.cpu_cores << '|'
            << a.ram_mb << '|' << a.disk_gb << '|'
            << state_field_escape(a.timezone) << '|'
            << state_field_escape(a.installed_at) << '|'
            << state_field_escape(a.created_at) << '|' << a.disk_used_bytes
            << '|' << state_field_escape(a.public_ip) << '|'
            << a.public_port << '|'
            << (a.stun_discovered ? "true" : "false") << '|'
            << state_field_escape(a.stun_server) << '|'
            << state_field_escape(a.turn_server) << '|'
            << a.public_tcp_port << '|' << a.public_udp_port << '|'
            << state_field_escape(a.turn_username) << '|'
            << state_field_escape(a.turn_password) << '|'
            << state_field_escape(a.nat_traversal_risk) << '|'
            << state_field_escape(safe_json_array_or_empty(a.mutation_history))
            << '|'
            << state_field_escape(
                   safe_json_array_or_empty(a.mutation_history_json))
            << '|'
            << state_field_escape(safe_json_array_or_empty(a.healing_history))
            << '|'
            << state_field_escape(
                   safe_json_array_or_empty(a.healing_history_json))
            << '|' << (a.turn_password_configured ? "true" : "false")
            << '\n';
      }
    });
  }

  std::string agents_json() const {
    std::lock_guard<std::mutex> lock(agent_registry_mutex_);
    std::ostringstream json;
    json << "{\"agents\":[";
    bool first = true;
    for (const auto &kv : agent_registry_) {
      const auto &a = kv.second;
      if (!first)
        json << ',';
      first = false;
      json << agent_record_json(a);
    }
    json << "]}";
    return json.str();
  }

  static std::string agent_record_json(const AgentRecord &a) {
    std::ostringstream json;
    json << "{\"agent_id\":\"" << json_escape(a.agent_id)
         << "\",\"agent_name\":\"" << json_escape(a.agent_name)
         << "\",\"hostname\":\"" << json_escape(a.hostname) << "\",\"ip\":\""
         << json_escape(a.agent_ip) << "\",\"os\":\"" << json_escape(a.os)
         << "\",\"arch\":\"" << json_escape(a.arch) << "\",\"kernel\":\""
         << json_escape(a.kernel) << "\",\"version\":\""
         << json_escape(a.version) << "\",\"status\":\""
         << json_escape(a.status) << "\",\"trust_state\":\""
         << json_escape(a.trust_state) << "\",\"last_seen\":\""
         << json_escape(a.last_seen) << "\",\"service_status\":\""
         << json_escape(a.service_status) << "\",\"security_state\":\""
         << json_escape(a.security_state) << "\",\"permissions\":\""
         << json_escape(a.permissions) << "\",\"fingerprint\":\""
         << json_escape(a.fingerprint) << "\",\"cpu_percent\":" << a.cpu_percent
         << ",\"mem_percent\":" << a.mem_percent
         << ",\"disk_total_bytes\":" << a.disk_total_bytes
         << ",\"disk_used_bytes\":" << a.disk_used_bytes
         << ",\"public_ip\":\"" << json_escape(a.public_ip)
         << "\",\"public_port\":" << a.public_port
         << ",\"public_tcp_port\":" << a.public_tcp_port
         << ",\"public_udp_port\":" << a.public_udp_port
         << ",\"stun_discovered\":"
         << (a.stun_discovered ? "true" : "false")
         << ",\"stun_server\":\"" << json_escape(a.stun_server)
         << "\",\"turn_server\":\"" << json_escape(a.turn_server) << "\""
         << ",\"turn_username\":\"" << json_escape(a.turn_username) << "\""
         << ",\"turn_password_configured\":"
         << ((a.turn_password_configured || !a.turn_password.empty()) ? "true"
                                                                      : "false")
         << ",\"nat_traversal_risk\":\""
         << json_escape(a.nat_traversal_risk) << "\""
         << ",\"connect_attempt\":" << a.connect_attempt
         << ",\"install_event\":\"" << json_escape(a.install_event) << "\""
         << ",\"install_event_time\":\"" << json_escape(a.install_event_time)
         << "\",\"mtls_port\":" << a.mtls_port
         << ",\"cpu_cores\":" << a.cpu_cores << ",\"ram_mb\":" << a.ram_mb
         << ",\"disk_gb\":" << a.disk_gb << ",\"timezone\":\""
         << json_escape(a.timezone) << "\",\"installed_at\":\""
         << json_escape(a.installed_at) << "\",\"created_at\":\""
         << json_escape(a.created_at) << "\",\"mutation_history\":"
         << safe_json_array_or_empty(a.mutation_history)
         << ",\"mutation_history_json\":"
         << safe_json_array_or_empty(a.mutation_history_json)
         << ",\"healing_history\":" << safe_json_array_or_empty(a.healing_history)
         << ",\"healing_history_json\":"
         << safe_json_array_or_empty(a.healing_history_json) << "}";
    return json.str();
  }

  static std::string request_path(const std::string &request) {
    const auto line_end = request.find("\r\n");
    const auto first_line = request.substr(0, line_end);
    const auto first_space = first_line.find(' ');
    if (first_space == std::string::npos)
      return "";
    const auto second_space = first_line.find(' ', first_space + 1);
    std::string path = first_line.substr(first_space + 1,
                                         second_space == std::string::npos
                                             ? std::string::npos
                                             : second_space - first_space - 1);
    const auto q = path.find('?');
    if (q != std::string::npos)
      path = path.substr(0, q);
    return path;
  }

  static bool agent_path_id(const std::string &request,
                            const std::string &suffix, std::string *agent_id) {
    const std::string path = request_path(request);
    constexpr std::string_view prefix = "/control/agents/";
    if (path.rfind(std::string(prefix), 0) != 0)
      return false;
    if (!suffix.empty()) {
      if (path.size() <= suffix.size() ||
          path.substr(path.size() - suffix.size()) != suffix)
        return false;
      *agent_id = url_decode(path.substr(
          prefix.size(), path.size() - prefix.size() - suffix.size()));
    } else {
      *agent_id = url_decode(path.substr(prefix.size()));
    }
    return safe_registry_id(*agent_id);
  }

  std::string single_agent_json(const std::string &agent_id,
                                int *status) const {
    std::lock_guard<std::mutex> lock(agent_registry_mutex_);
    const auto it = agent_registry_.find(agent_id);
    if (it == agent_registry_.end()) {
      *status = 404;
      return "{\"error\":\"not_found\"}";
    }
    *status = 200;
    return agent_record_json(it->second);
  }

  std::string create_enrollment_ticket(const std::string &request,
                                       int *status) {
    const auto body = body_of(request);
    EnrollmentTicket t;
    t.agent_id = json_string_field(body, "agent_id");
    t.agent_name = json_string_field(body, "agent_name");
    t.token_sha256 = token_hash(json_string_field(body, "token"));
    t.expires_at = json_string_field(body, "expires_at");
    t.permissions = json_string_field(body, "permissions");
    t.created_at = ExecutionEventBus::now_iso8601();
    if (!safe_registry_id(t.agent_id) || t.agent_name.empty() ||
        t.expires_at.empty() || t.permissions.empty()) {
      *status = 400;
      return "{\"error\":\"invalid_enrollment_ticket\"}";
    }
    const auto raw_token = json_string_field(body, "token");
    if (raw_token.size() < 24) {
      *status = 400;
      return "{\"error\":\"weak_enrollment_token\"}";
    }

    std::lock_guard<std::mutex> lock(agent_registry_mutex_);
    enrollment_tickets_[t.agent_id] = t;
    auto &agent = agent_registry_[t.agent_id];
    if (agent.agent_id.empty()) {
      agent.agent_id = t.agent_id;
      agent.status = "awaiting_install";
      agent.trust_state = "token_issued";
    }
    agent.agent_name = t.agent_name;
    agent.permissions = t.permissions;
    save_enrollment_tickets_locked();
    save_agent_registry_locked();

    *status = 200;
    return "{\"ok\":true,\"agent_id\":\"" + json_escape(t.agent_id) +
           "\",\"agent_name\":\"" + json_escape(t.agent_name) + "\"}";
  }

  std::string update_turn_credentials(const std::string &request,
                                      const AuthIdentity &identity,
                                      const std::string &client_ip,
                                      int *status) {
    const auto body = body_of(request);
    const auto username = json_string_field(body, "turn_username");
    const auto password = json_string_field(body, "turn_password");
    const auto expiry = json_string_field(body, "expiry");
    if (username.empty() || password.empty() || expiry.empty()) {
      *status = 400;
      return "{\"error\":\"missing_turn_credentials\"}";
    }

    setenv("TSH_TURN_USERNAME", username.c_str(), 1);
    setenv("TSH_TURN_PASSWORD", password.c_str(), 1);
    setenv("TSH_TURN_EXPIRY", expiry.c_str(), 1);
    publish_admin_action(identity, client_ip, "/control/turn/credentials",
                         "turn_credentials_updated",
                         "expiry=" + expiry);

    *status = 200;
    return "{\"ok\":true,\"turn_username\":\"" + json_escape(username) +
           "\",\"expiry\":\"" + json_escape(expiry) + "\"}";
  }

  void publish_admin_action(const AuthIdentity &identity,
                            const std::string &client_ip,
                            const std::string &command,
                            const std::string &state,
                            const std::string &detail) {
    ExecutionEvent event;
    event.type = ExecutionEventType::AdminAction;
    event.request_id = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    event.user = identity.user;
    event.tenant = identity.tenant;
    event.client_ip = client_ip;
    event.command = command;
    event.state = state;
    event.detail = detail;
    event.result = "ok";
    event_bus_->publish(std::move(event));
  }

  std::string approve_agent(const std::string &request,
                            const AuthIdentity &identity,
                            const std::string &client_ip, int *status) {
    const auto body = body_of(request);
    const auto agent_id = json_string_field(body, "agent_id");
    const auto action = json_string_field(body, "action");
    if (!safe_registry_id(agent_id) ||
        (action != "approve" && action != "deny")) {
      *status = 400;
      return "{\"error\":\"invalid_agent_action\"}";
    }
    std::lock_guard<std::mutex> lock(agent_registry_mutex_);
    auto it = agent_registry_.find(agent_id);
    if (it == agent_registry_.end()) {
      *status = 404;
      return "{\"error\":\"agent_not_found\"}";
    }
    it->second.trust_state = action == "approve" ? "approved" : "denied";
    if (action == "deny")
      it->second.status = "denied";
    save_agent_registry_locked();
    publish_admin_action(identity, client_ip, "/control/agents/approve",
                         action == "approve" ? "agent_approved"
                                             : "agent_denied",
                         "agent_id=" + agent_id);
    *status = 200;
    return "{\"ok\":true}";
  }

  std::string delete_agent(const std::string &request,
                           const AuthIdentity &identity,
                           const std::string &client_ip, int *status) {
    const auto body = body_of(request);
    const auto agent_id = json_string_field(body, "agent_id");
    if (!safe_registry_id(agent_id)) {
      *status = 400;
      return "{\"error\":\"invalid_agent_id\"}";
    }
    {
      std::lock_guard<std::mutex> lock(agent_registry_mutex_);
      agent_registry_.erase(agent_id);
      enrollment_tickets_.erase(agent_id);
      save_enrollment_tickets_locked();
      save_agent_registry_locked();
    }

    publish_admin_action(identity, client_ip, "/control/agents/delete",
                         "agent_deleted", "agent_id=" + agent_id);

    const auto meta = AgentIdentity::load_metadata();
    if (agent_id == meta.agent_id) {
      start_uninstall_sequence_async(identity.user.empty() ? "http"
                                                           : identity.user);
    }

    *status = 200;
    return "{\"ok\":true}";
  }

  std::string validate_uninstall_request(const std::string &request,
                                         int *status) const {
    const auto confirm = json_string_field(body_of(request), "confirm");
    const auto meta = AgentIdentity::load_metadata();
    if (confirm != meta.agent_id) {
      *status = 400;
      return "{\"error\":\"agent_id_mismatch\"}";
    }
    *status = 200;
    return "{\"status\":\"uninstall_started\"}";
  }

  void start_uninstall_sequence_async(const std::string &controller_id) {
    std::shared_ptr<StructuredAuditLogger> audit;
    std::shared_ptr<AgentEnrollment> enrollment;
    {
      std::lock_guard<std::mutex> lock(uninstall_mutex_);
      audit = uninstall_audit_;
      enrollment = uninstall_enrollment_;
    }
    if (!audit || !enrollment)
      return;
    auto api = weak_from_this().lock();
    if (!api)
      return;
    std::thread([audit, enrollment, api, controller_id]() {
      run_uninstall_sequence(*audit, *enrollment, api.get(), controller_id);
    }).detach();
  }

  std::string rename_agent(const std::string &agent_id,
                           const std::string &request,
                           const AuthIdentity &identity,
                           const std::string &client_ip, int *status) {
    const auto name = json_string_field(body_of(request), "name");
    if (!safe_registry_id(agent_id) || name.empty() || name.size() > 64) {
      *status = 400;
      return "{\"error\":\"invalid_name\"}";
    }
    std::lock_guard<std::mutex> lock(agent_registry_mutex_);
    auto it = agent_registry_.find(agent_id);
    if (it == agent_registry_.end()) {
      *status = 404;
      return "{\"error\":\"agent_not_found\"}";
    }
    it->second.agent_name = name;
    auto ticket_it = enrollment_tickets_.find(agent_id);
    if (ticket_it != enrollment_tickets_.end())
      ticket_it->second.agent_name = name;
    save_enrollment_tickets_locked();
    save_agent_registry_locked();
    publish_admin_action(identity, client_ip,
                         "/control/agents/" + agent_id + "/rename",
                         "agent_renamed", "agent_id=" + agent_id);
    *status = 200;
    return "{\"ok\":true,\"agent_id\":\"" + json_escape(agent_id) +
           "\",\"name\":\"" + json_escape(name) + "\"}";
  }

  std::vector<std::string> take_queued_commands_locked(
      const std::string &agent_id) {
    std::vector<std::string> commands;
    auto it = queued_commands_.find(agent_id);
    if (it == queued_commands_.end())
      return commands;
    while (!it->second.empty()) {
      commands.push_back(it->second.front());
      it->second.pop_front();
    }
    queued_commands_.erase(it);
    return commands;
  }

  std::string receive_controller_reachout(const std::string &request,
                                          int *status) {
    const std::string message = json_string_field(body_of(request), "message");
    std::shared_ptr<StructuredAuditLogger> audit;
    std::shared_ptr<AgentEnrollment> enrollment;
    {
      std::lock_guard<std::mutex> lock(uninstall_mutex_);
      audit = uninstall_audit_;
      enrollment = uninstall_enrollment_;
    }
    if (audit)
      audit->log_event("controller", "controller_reachout", "/control/bond",
                       message.empty() ? "received" : message);
    if (enrollment) // FIX: only the real runtime enrollment instance can wake call-home.
      (void)enrollment->force_reconnect(); // FIX: this now signals run_loop instead of blocking the HTTP worker.
    *status = 200;
    return "{\"status\":\"reconnecting\"}";
  }

  std::string receive_agent_enrollment(const std::string &request,
                                       const std::string &client_ip,
                                       int *status) {
    const auto body = body_of(request);
    const auto event_type = json_string_field(body, "event_type");
    const auto agent_id = json_string_field(body, "agent_id");
    const auto token = json_string_field(body, "token");
    if (!safe_registry_id(agent_id)) { // FIX: token is no longer required on post-enrollment heartbeats.
      *status = 400;
      return "{\"error\":\"missing_agent_id\"}"; // FIX: report the actual missing field.
    }

    bool sync_ack = false;
    std::string sync_summary;

    std::lock_guard<std::mutex> lock(agent_registry_mutex_);
    const auto ticket_it = enrollment_tickets_.find(agent_id);
    const auto now = ExecutionEventBus::now_iso8601();
    const bool has_token = !token.empty(); // FIX: first enrollment authenticates by token; later heartbeats use existing identity.
    auto existing_it = agent_registry_.find(agent_id); // FIX: tokenless heartbeat must match an already-known agent.
    const std::string reported_fingerprint = json_string_field(body, "fingerprint"); // FIX: bind tokenless heartbeat to the stored fingerprint.
    if (has_token) { // FIX: preserve token validation for initial enrollment and manual sync tests.
      if (ticket_it == enrollment_tickets_.end() ||
          !constant_time_eq(ticket_it->second.token_sha256, token_hash(token))) {
        *status = 403;
        return "{\"error\":\"invalid_enrollment_token\"}";
      }
      if (!ticket_it->second.expires_at.empty() &&
          now > ticket_it->second.expires_at) {
        *status = 403;
        return "{\"error\":\"enrollment_token_expired\"}";
      }
    } else if (existing_it == agent_registry_.end() || // FIX: reject tokenless first contact.
               (!existing_it->second.fingerprint.empty() &&
                existing_it->second.fingerprint != reported_fingerprint)) { // FIX: reject tokenless spoofing for known agents.
      *status = 403;
      return "{\"error\":\"agent_identity_required\"}"; // FIX: explain why heartbeat was rejected.
    }

    std::string mutation_history;
    std::string mutation_history_json;
    std::string healing_history;
    std::string healing_history_json;

    if (body.find("\"pending_sync\"") != std::string::npos) {
      const int events = count_json_array_objects(body, "events");
      const int mutations =
          static_cast<int>(json_number_field(body, "mutations_applied", 0.0));
      const int healing =
          static_cast<int>(json_number_field(body, "healing_events", 0.0));
      const auto minutes = static_cast<int64_t>(
          json_number_field(body, "separation_minutes", 0.0));
      sync_summary = "Received " + std::to_string(events) + " events, " +
                     std::to_string(mutations) + " mutations, " +
                     std::to_string(healing) +
                     " healing records. Agent was offline " +
                     human_duration(minutes) + ".";
      append_sync_log(agent_id, sync_summary);
      {
        std::lock_guard<std::mutex> sync_lock(sync_mutex_);
        pending_sync_acks_[agent_id] = true;
      }
      sync_ack = true;
      mutation_history = json_array_field_raw(body, "mutation_history");
      mutation_history_json = json_array_field_raw(body, "mutation_history_json");
      healing_history = json_array_field_raw(body, "healing_history");
      healing_history_json = json_array_field_raw(body, "healing_history_json");
    }

    auto &agent = agent_registry_[agent_id];
    if (agent.agent_id.empty())
      agent.agent_id = agent_id;
    agent.agent_name = ticket_it == enrollment_tickets_.end() // FIX: tokenless heartbeats keep existing display name.
                           ? (agent.agent_name.empty() ? agent_id : agent.agent_name)
                           : ticket_it->second.agent_name;
    agent.hostname = json_string_field(body, "hostname");
    const auto reported_ip = json_string_field(body, "ip_address");
    agent.agent_ip = unusable_reported_ip(reported_ip) ? client_ip : reported_ip;
    agent.os = json_string_field(body, "os");
    agent.arch = json_string_field(body, "arch");
    agent.kernel = json_string_field(body, "kernel");
    agent.version = json_string_field(body, "version");
    agent.service_status = json_string_field(body, "service_status");
    agent.security_state = json_string_field(body, "security_state");
    agent.permissions = ticket_it == enrollment_tickets_.end() // FIX: tokenless heartbeats keep existing permissions.
                            ? agent.permissions
                            : ticket_it->second.permissions;
    agent.fingerprint = json_string_field(body, "fingerprint");
    const std::string safe_mutation_history = safe_json_array_or_empty(mutation_history); // FIX: normalize before deciding whether to overwrite stored GUI history.
    if (safe_mutation_history != "[]") // FIX: empty incremental sync arrays must not erase prior mutation history.
      agent.mutation_history = safe_json_array_or_empty(mutation_history); // FIX: preserve non-empty controller-visible mutation history.
    const std::string safe_mutation_history_json = safe_json_array_or_empty(mutation_history_json); // FIX: normalize stringified mutation history.
    if (safe_mutation_history_json != "[]") // FIX: do not clear prior mutation_history_json on empty later sync.
      agent.mutation_history_json = safe_mutation_history_json; // FIX: preserve non-empty raw mutation history for GUI.
    const std::string safe_healing_history = safe_json_array_or_empty(healing_history); // FIX: normalize before deciding whether to overwrite stored healing history.
    if (safe_healing_history != "[]") // FIX: empty incremental sync arrays must not erase prior healing history.
      agent.healing_history = safe_healing_history; // FIX: preserve non-empty controller-visible healing history.
    const std::string safe_healing_history_json = safe_json_array_or_empty(healing_history_json); // FIX: normalize stringified healing history.
    if (safe_healing_history_json != "[]") // FIX: do not clear prior healing_history_json on empty later sync.
      agent.healing_history_json = safe_healing_history_json; // FIX: preserve non-empty raw healing history for GUI.
    agent.cpu_percent = json_number_field(body, "cpu_percent", 0.0);
    agent.mem_percent = json_number_field(body, "mem_percent", 0.0);
    agent.disk_total_bytes = static_cast<unsigned long long>(
        json_number_field(body, "disk_total_bytes", 0.0));
    agent.disk_used_bytes = static_cast<unsigned long long>(
        json_number_field(body, "disk_used_bytes", 0.0));
    if (body.find("\"public_ip\"") != std::string::npos)
      agent.public_ip = json_string_field(body, "public_ip");
    agent.public_tcp_port = static_cast<uint16_t>(json_number_field(
        body, "public_tcp_port",
        json_number_field(body, "public_port", agent.public_tcp_port)));
    agent.public_udp_port = static_cast<uint16_t>(json_number_field(
        body, "public_udp_port", agent.public_udp_port));
    agent.public_port = agent.public_tcp_port;
    if (body.find("\"public_port\"") != std::string::npos) {
      try {
        agent.public_port = static_cast<uint16_t>(
            json_number_field(body, "public_port", agent.public_port));
        if (body.find("\"public_tcp_port\"") == std::string::npos)
          agent.public_tcp_port = agent.public_port;
      } catch (...) {
      }
    }
    agent.stun_discovered =
        body.find("\"stun_discovered\":true") != std::string::npos;
    if (body.find("\"stun_server\"") != std::string::npos)
      agent.stun_server = json_string_field(body, "stun_server");
    if (body.find("\"turn_server\"") != std::string::npos)
      agent.turn_server = json_string_field(body, "turn_server");
    if (body.find("\"turn_username\"") != std::string::npos)
      agent.turn_username = json_string_field(body, "turn_username");
    if (body.find("\"turn_password\"") != std::string::npos) {
      agent.turn_password = json_string_field(body, "turn_password");
      agent.turn_password_configured = !agent.turn_password.empty();
    } else if (body.find("\"turn_password_configured\":true") !=
               std::string::npos) {
      agent.turn_password_configured = true;
    }
    if (auto v = json_string_field(body, "nat_traversal_risk"); !v.empty())
      agent.nat_traversal_risk = v;
    agent.connect_attempt =
        static_cast<int>(json_number_field(body, "connect_attempt", 0.0));
    agent.mtls_port = static_cast<int>(json_number_field(
        body, "mtls_port", static_cast<double>(agent.mtls_port)));
    agent.cpu_cores =
        static_cast<int>(json_number_field(body, "cpu_cores", agent.cpu_cores));
    agent.ram_mb =
        static_cast<int>(json_number_field(body, "ram_mb", agent.ram_mb));
    agent.disk_gb =
        static_cast<int>(json_number_field(body, "disk_gb", agent.disk_gb));
    const auto timezone = json_string_field(body, "timezone");
    if (!timezone.empty())
      agent.timezone = timezone;
    const auto installed_at = json_string_field(body, "installed_at");
    if (!installed_at.empty())
      agent.installed_at = installed_at;
    if (agent.created_at.empty())
      agent.created_at = now;
    agent.last_seen = now;
    const bool heartbeat = event_type == "heartbeat";
    if (event_type == "install_started") {
      agent.status = "installing";
      agent.install_event = "install_started";
      agent.install_event_time = now;
    } else if (event_type == "install_complete") {
      agent.status = "installed";
      agent.install_event = "install_complete";
      agent.install_event_time = now;
    } else if (event_type == "install_error") {
      agent.status = "install_failed";
      agent.install_event = "install_error";
      agent.install_event_time = now;
    } else if (event_type == "ready")
      agent.status = "requesting_auth";
    else if (heartbeat) {
      if (agent.trust_state == "approved")
        agent.status = "online";
      else if (agent.trust_state == "denied")
        agent.status = "denied";
    }

    if (!heartbeat && (agent.trust_state.empty() ||
                       agent.trust_state == "token_issued" ||
                       agent.trust_state == "pending")) {
      if (event_type == "ready" || event_type == "install_complete")
        agent.trust_state = "pending_approval";
      else
        agent.trust_state = "pending";
    }
    if (agent.trust_state == "denied")
      agent.status = "denied";
    else if (agent.trust_state == "approved")
      agent.status = "online";
    else if (agent.status.empty())
      agent.status = "requesting_auth";
    save_agent_registry_locked();
    {
      const auto enrollment_path =
          controller_state_dir() / "controller_enrollment.json";
      std::ofstream out(enrollment_path, std::ios::trunc);
      if (out) {
        out << "{\"controller_id\":\""
            << json_escape(json_string_field(body, "controller_id"))
            << "\",\"agent_id\":\"" << json_escape(agent.agent_id)
            << "\",\"agent_name\":\"" << json_escape(agent.agent_name)
            << "\",\"hostname\":\"" << json_escape(agent.hostname)
            << "\",\"state\":\"" << json_escape(agent.trust_state)
            << "\",\"fingerprint\":\"" << json_escape(agent.fingerprint)
            << "\",\"last_seen\":\"" << json_escape(agent.last_seen) << "\"}";
      }
    }

    ExecutionEvent event;
    event.type = ExecutionEventType::Authenticated;
    event.user = agent.agent_name;
    event.client_ip = client_ip;
    event.worker = agent.agent_id;
    event.state = "agent_" + agent.trust_state;
    event.detail =
        event_type.empty() ? "agent auth request" : event_type + " from agent";
    event.result = "ok";
    event_bus_->publish(std::move(event));

    const auto queued = take_queued_commands_locked(agent_id);
    *status = 200;
    std::ostringstream response;
    response << "{\"ok\":true,\"state\":\"" << json_escape(agent.trust_state)
             << "\",\"sync_ack\":" << (sync_ack ? "true" : "false");
    if (!sync_summary.empty()) {
      response << ",\"sync_summary\":\"" << json_escape(sync_summary)
               << "\",\"updated_rulebook\":null";
    }
    if (!queued.empty()) {
      response << ",\"queued_commands\":[";
      for (std::size_t i = 0; i < queued.size(); ++i) {
        if (i != 0)
          response << ',';
        response << '"' << json_escape(queued[i]) << '"';
      }
      response << "]";
    }
    response << "}";
    return response.str();
  }

  std::string agent_source_archive(const std::string &request, int *status,
                                   std::string *content_type) {
    if (!tsh::Config::read_bool("TSH_ENABLE_AGENT_SOURCE_DOWNLOAD", false)) {
      *status = 410;
      return "{\"error\":\"agent_source_download_disabled\"}";
    }

    const auto agent_id = query_value(request, "agent_id");
    const auto token = query_value(request, "token");
    if (!safe_registry_id(agent_id) || token.empty()) {
      *status = 400;
      return "{\"error\":\"missing_agent_id_or_token\"}";
    }
    {
      std::lock_guard<std::mutex> lock(agent_registry_mutex_);
      const auto ticket_it = enrollment_tickets_.find(agent_id);
      if (ticket_it == enrollment_tickets_.end() ||
          !constant_time_eq(ticket_it->second.token_sha256,
                            token_hash(token))) {
        *status = 403;
        return "{\"error\":\"invalid_enrollment_token\"}";
      }
    }

    const std::string path = env_value("TSH_AGENT_SOURCE_TAR");
    if (path.empty()) {
      *status = 503;
      return "{\"error\":\"agent_source_not_configured\"}";
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
      *status = 404;
      return "{\"error\":\"agent_source_not_found\"}";
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    *content_type = "application/gzip";
    *status = 200;
    return buffer.str();
  }

  void record_trace(const std::string &request_id, const std::string &command,
                    const std::string &user, const std::string &tenant, bool ok,
                    long long duration_ms) {
    TraceRecord trace;
    trace.job_id = request_id;
    trace.command = command;
    trace.user = user;
    trace.tenant = tenant;
    trace.worker = "local";
    trace.start_time = ExecutionEventBus::now_iso8601();
    trace.end_time = trace.start_time;
    trace.duration_ms = duration_ms;
    trace.exit_code = ok ? 0 : -1;
    for (const auto &event : event_bus_->snapshot()) {
      if (event.request_id == request_id) {
        trace.events.push_back(event);
      }
    }
    std::lock_guard<std::mutex> lock(traces_mutex_);
    traces_.push_front(std::move(trace));
    while (traces_.size() > 1000) {
      traces_.pop_back();
    }
    save_traces_locked();
  }

  std::string traces_json() const {
    std::lock_guard<std::mutex> lock(traces_mutex_);
    std::ostringstream json;
    json << "[";
    bool first_trace = true;
    for (const auto &trace : traces_) {
      if (!first_trace)
        json << ',';
      first_trace = false;
      json << "{\"job_id\":\"" << json_escape(trace.job_id)
           << "\",\"command\":\"" << json_escape(trace.command)
           << "\",\"user\":\"" << json_escape(trace.user) << "\",\"tenant\":\""
           << json_escape(trace.tenant) << "\",\"worker\":\""
           << json_escape(trace.worker) << "\",\"start_time\":\""
           << json_escape(trace.start_time) << "\",\"end_time\":\""
           << json_escape(trace.end_time)
           << "\",\"duration_ms\":" << trace.duration_ms
           << ",\"exit_code\":" << trace.exit_code << ",\"events\":[";
      bool first_event = true;
      for (const auto &event : trace.events) {
        if (!first_event)
          json << ',';
        first_event = false;
        json << "{\"sequence\":" << event.sequence << ",\"type\":\""
             << ExecutionEventBus::type_name(event.type) << "\",\"state\":\""
             << json_escape(event.state) << "\",\"detail\":\""
             << json_escape(event.detail) << "\"}";
      }
      json << "]}";
    }
    json << "]";
    return json.str();
  }

  static void set_socket_timeout(int fd, int opt, int timeout_ms) {
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, opt, &tv, sizeof(tv));
  }

  static int env_int(const char *name, int fallback, int min_value,
                     int max_value) {
    if (const char *raw = std::getenv(name)) {
      try {
        return std::clamp(std::stoi(raw), min_value, max_value);
      } catch (...) {
      }
    }
    return fallback;
  }

  static void set_socket_timeout_seconds(int fd, int opt, int seconds) {
    timeval tv{};
    tv.tv_sec = seconds;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, opt, &tv, sizeof(tv));
  }

  static std::size_t content_length_of(const std::string &request) {
    const std::string value = header_value(request, "Content-Length");
    if (value.empty())
      return 0;
    if (!std::all_of(value.begin(), value.end(),
                     [](unsigned char c) { return std::isdigit(c); }))
      return 0;
    try {
      return std::stoull(value);
    } catch (...) {
      return 0;
    }
  }

  bool read_http_request(SSL *ssl, int client_fd, std::string *request,
                         bool *too_large) const {
    request->clear();
    *too_large = false;
    request->reserve(4096);
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(kHttpReadTimeoutMs);
    while (running_.load() && std::chrono::steady_clock::now() < deadline) {
      if (!ssl || SSL_pending(ssl) <= 0) { // FIX: OpenSSL may already hold decrypted bytes for large bodies.
        fd_set reads; // FIX: wait on the socket only when TLS has no pending plaintext.
        FD_ZERO(&reads); // FIX: initialize select set.
        FD_SET(client_fd, &reads); // FIX: monitor client socket readiness.
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()); // FIX: preserve existing bounded read deadline.
        timeval tv{}; // FIX: select timeout follows remaining request budget.
        tv.tv_sec = static_cast<long>(remaining.count() / 1000); // FIX: seconds part for select.
        tv.tv_usec = static_cast<long>((remaining.count() % 1000) * 1000); // FIX: microseconds part for select.
        const int ready = select(client_fd + 1, &reads, nullptr, nullptr, &tv); // FIX: wait for more network data.
        if (ready < 0 && errno == EINTR) // FIX: retry interrupted select.
          continue;
        if (ready <= 0) // FIX: timeout or select failure means incomplete request.
          return false;
      }

      char buffer[2048];
      const ssize_t n = ssl ? SSL_read(ssl, buffer, sizeof(buffer))
                            : recv(client_fd, buffer, sizeof(buffer), 0);
      if (ssl && n <= 0) { // FIX: OpenSSL WANT_READ/WANT_WRITE is not a failed request.
        const int ssl_err = SSL_get_error(ssl, static_cast<int>(n)); // FIX: inspect TLS read state.
        if (ssl_err == SSL_ERROR_WANT_READ || ssl_err == SSL_ERROR_WANT_WRITE) // FIX: retry transient TLS readiness.
          continue; // FIX: keep waiting until the existing read deadline.
      }
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        return false;
      request->append(buffer, static_cast<std::size_t>(n));
      if (request->size() > kMaxHttpRequestBytes) {
        *too_large = true;
        return true;
      }
      const auto header_end = request->find("\r\n\r\n");
      if (header_end != std::string::npos) {
        if (header_end + 4 > kMaxHttpHeaderBytes) {
          *too_large = true;
          return true;
        }
        const auto body_needed = content_length_of(*request);
        if (body_needed > kMaxHttpRequestBytes - (header_end + 4)) {
          *too_large = true;
          return true;
        }
        if (request->size() >= header_end + 4 + body_needed)
          return true;
      } else if (request->size() > kMaxHttpHeaderBytes) {
        *too_large = true;
        return true;
      }
    }
    return false;
  }

  void handle_request(int client_fd, std::string client_ip) {
    struct ConnectionGuard {
      Metrics &metrics;
      std::atomic<std::size_t> &active_http;
      int fd;
      SSL *ssl = nullptr;
      ConnectionGuard(Metrics &m, std::atomic<std::size_t> &a, int f)
          : metrics(m), active_http(a), fd(f) {
        active_http.fetch_add(1, std::memory_order_relaxed);
        metrics.connection_opened();
      }
      ~ConnectionGuard() {
        if (ssl) {
          SSL_shutdown(ssl);
          SSL_free(ssl);
        }
        if (fd >= 0)
          close(fd);
        metrics.connection_closed();
        active_http.fetch_sub(1, std::memory_order_relaxed);
      }
    } guard(metrics_, active_http_connections_, client_fd);

    set_socket_timeout(client_fd, SO_RCVTIMEO, kHttpReadTimeoutMs);
    set_socket_timeout(client_fd, SO_SNDTIMEO, kHttpWriteTimeoutMs);
    guard.ssl = SSL_new(tls_ctx_);
    if (!guard.ssl)
      return;
    SSL_set_fd(guard.ssl, client_fd);
    if (SSL_accept(guard.ssl) != 1) { // FIX: log handshake failures instead of silent closes.
      const unsigned long err = ERR_get_error(); // FIX: capture OpenSSL reason for diagnostics.
      std::cerr << "[HttpApi] TLS accept failed"; // FIX: explain empty client responses.
      if (err != 0) // FIX: avoid printing empty OpenSSL strings.
        std::cerr << " error=" << ERR_error_string(err, nullptr); // FIX: include TLS error detail.
      std::cerr << "\n"; // FIX: terminate diagnostic line.
      return;
    }

    std::string request;
    bool request_too_large = false;
    if (!read_http_request(guard.ssl, client_fd, &request, &request_too_large)) { // FIX: log read failures before returning without response.
      std::cerr << "[HttpApi] failed to read HTTP request from " << client_ip << "\n"; // FIX: diagnose silent request drops.
      return;
    }
    if (request_too_large) {
      send_http_response(guard.ssl, client_fd, 413,
                         "{\"error\":\"request_too_large\"}");
      return;
    }

    try { // FIX: handler failures must become HTTP/log diagnostics, not empty TLS responses.
    // ── /healthz ──────────────────────────────────────────────────────────
    if (request.rfind("GET /healthz", 0) == 0 ||
        request.rfind("GET /health ", 0) == 0) {
      send_http_response(guard.ssl, client_fd, 200, "{\"status\":\"ok\"}");

      // ── /agent-info ──────────────────────────────────────────────────────
    } else if (request.rfind("GET /agent-info", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_CLUSTER_STATUS,
                            "/agent-info");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, agent_info_json());
      }

      // ── /audit-log ───────────────────────────────────────────────────────
    } else if (request.rfind("GET /audit-log", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_AUDIT_LOG,
                            "/audit-log");

      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);

      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, audit_log_json());
      }

      // ── /control/mutation/status ────────────────────────────────────────
    } else if (request.rfind("GET /control/mutation/status", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_CLUSTER_STATUS,
                            "/control/mutation/status");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, mutation_status_json());
      }

      // ── /control/healing/history ───────────────────────────────────────
    } else if (request.rfind("GET /control/healing/history", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::MANAGE_CLUSTER,
                            "/control/healing/history");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, healing_history_json());
      }

      // ── /control/agent/source ───────────────────────────────────────────
    } else if (request.rfind("GET /control/agent/source", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::MANAGE_CLUSTER,
                            "/control/agent/source");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        int status = 200;
        std::string content_type = "application/json";
        const auto body = agent_source_archive(request, &status, &content_type);
        send_http_response(guard.ssl, client_fd, status, body, content_type);
      }

      // ── /control/health ─────────────────────────────────────────────────
    } else if (request.rfind("GET /control/health", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_SYSTEM_METRICS,
                            "/control/health");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        const auto uptime = std::chrono::duration_cast<std::chrono::seconds>(
                                std::chrono::steady_clock::now() - started_at_)
                                .count();
        std::ostringstream body;
        body << "{\"status\":\"ok\",\"uptime_s\":" << uptime
             << ",\"active_http_requests\":" << metrics_.active_connections()
             << ",\"api_requests_total\":" << metrics_.requests_total() << "}";
        send_http_response(guard.ssl, client_fd, 200, body.str());
      }

      // ── /metrics ──────────────────────────────────────────────────────────
    } else if (request.rfind("GET /metrics", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_SYSTEM_METRICS,
                            "/metrics");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200,
                           metrics_.prometheus(http_queue_depth()),
                           "text/plain");
      }

      // ── /control/events ───────────────────────────────────────────────────
    } else if (request.rfind("GET /control/events", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_CLUSTER_STATUS,
                            "/control/events");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, events_json(request));
      }

      // ── /control/workers ──────────────────────────────────────────────────
    } else if (request.rfind("GET /control/workers", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_CLUSTER_STATUS,
                            "/control/workers");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, workers_json());
      }

      // ── /control/security ─────────────────────────────────────────────────
    } else if (request.rfind("GET /control/security", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_AUDIT_LOG,
                            "/control/security");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, security_events_json());
      }

      // ── /control/traces ───────────────────────────────────────────────────
    } else if (request.rfind("GET /control/traces", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_CLUSTER_STATUS,
                            "/control/traces");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, traces_json());
      }

      // ── /control/sysinfo (NEW) ────────────────────────────────────────────
    } else if (request.rfind("GET /control/sysinfo", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_CLUSTER_STATUS,
                            "/control/sysinfo");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, sysinfo_json());
      }

      // ── /control/connected (NEW) ──────────────────────────────────────────
    } else if (request.rfind("GET /control/connected", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_CLUSTER_STATUS,
                            "/control/connected");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, connected_json());
      }

      // ── GET /control/agents/<agent_id> ───────────────────────────────────
    } else if (request.rfind("GET /control/agents/", 0) == 0) {
      std::string agent_id;
      if (!agent_path_id(request, "", &agent_id)) {
        send_http_response(guard.ssl, client_fd, 400,
                           "{\"error\":\"invalid_agent_id\"}");
      } else {
        auto auth =
            authorize(request, client_ip, Permission::READ_CLUSTER_STATUS,
                      "/control/agents/" + agent_id);
        if (!auth.ok) {
          const int code = auth.rate_limited ? 429 : 401;
          const std::string body = auth.rate_limited
                                       ? "{\"error\":\"rate limit exceeded\"}"
                                       : "{\"error\":\"unauthorized\"}";
          send_http_response(guard.ssl, client_fd, code, body);
        } else if (auth.forbidden) {
          send_http_response(guard.ssl, client_fd, 403,
                             "{\"error\":\"forbidden\"}");
        } else {
          int status = 200;
          const auto body = single_agent_json(agent_id, &status);
          send_http_response(guard.ssl, client_fd, status, body);
        }
      }

      // ── /control/agents ──────────────────────────────────────────────────
    } else if (request.rfind("GET /control/agents", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_CLUSTER_STATUS,
                            "/control/agents");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, agents_json());
      }

      // ── POST /control/enrollment/create ──────────────────────────────────
    } else if (request.rfind("POST /control/enrollment/create", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::MANAGE_CLUSTER,
                            "/control/enrollment/create");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        int status = 200;
        const auto body = create_enrollment_ticket(request, &status);
        send_http_response(guard.ssl, client_fd, status, body);
      }

      // ── POST /control/turn/credentials ──────────────────────────────────
    } else if (request.rfind("POST /control/turn/credentials", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::ADMIN,
                            "/control/turn/credentials");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        int status = 200;
        const auto body =
            update_turn_credentials(request, auth, client_ip, &status);
        send_http_response(guard.ssl, client_fd, status, body);
      }

      // ── POST /control/agents/approve ─────────────────────────────────────
    } else if (request.rfind("POST /control/agents/approve", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::MANAGE_CLUSTER,
                            "/control/agents/approve");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        int status = 200;
        const auto body = approve_agent(request, auth, client_ip, &status);
        send_http_response(guard.ssl, client_fd, status, body);
      }

      // ── POST /control/agents/delete ──────────────────────────────────────
    } else if (request.rfind("POST /control/agents/delete", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::MANAGE_CLUSTER,
                            "/control/agents/delete");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        int status = 200;
        const auto body = delete_agent(request, auth, client_ip, &status);
        send_http_response(guard.ssl, client_fd, status, body);
      }

      // ── POST /control/agent/uninstall ───────────────────────────────────
    } else if (request.rfind("POST /control/agent/uninstall", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::ADMIN,
                            "/control/agent/uninstall");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        int status = 200;
        const auto body = validate_uninstall_request(request, &status);
        send_http_response(guard.ssl, client_fd, status, body);
        if (status == 200)
          start_uninstall_sequence_async(auth.user.empty() ? "http"
                                                           : auth.user);
      }

      // ── POST /control/mutate ────────────────────────────────────────────
    } else if (request.rfind("POST /control/mutate", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::ADMIN,
                            "/control/mutate");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        int status = 202;
        const auto body = receive_mutation(request, &status);
        send_http_response(guard.ssl, client_fd, status, body);
      }

      // ── POST /control/bond/reachout ─────────────────────────────────────
    } else if (request.rfind("POST /control/bond/reachout", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::ADMIN,
                            "/control/bond/reachout");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        int status = 200;
        const auto body = receive_controller_reachout(request, &status);
        send_http_response(guard.ssl, client_fd, status, body);
      }

      // ── POST /control/agents/<agent_id>/rename ───────────────────────────
    } else if (request.rfind("POST /control/agents/", 0) == 0) {
      std::string agent_id;
      if (!agent_path_id(request, "/rename", &agent_id)) {
        send_http_response(guard.ssl, client_fd, 400,
                           "{\"error\":\"invalid_agent_id\"}");
      } else {
        auto auth = authorize(request, client_ip, Permission::MANAGE_CLUSTER,
                              "/control/agents/" + agent_id + "/rename");
        if (!auth.ok) {
          const int code = auth.rate_limited ? 429 : 401;
          const std::string body = auth.rate_limited
                                       ? "{\"error\":\"rate limit exceeded\"}"
                                       : "{\"error\":\"unauthorized\"}";
          send_http_response(guard.ssl, client_fd, code, body);
        } else if (auth.forbidden) {
          send_http_response(guard.ssl, client_fd, 403,
                             "{\"error\":\"forbidden\"}");
        } else {
          int status = 200;
          const auto body = rename_agent(agent_id, request, auth, client_ip, &status);
          send_http_response(guard.ssl, client_fd, status, body);
        }
      }

      // ── POST /control/agent/enroll ───────────────────────────────────────
      // Agents authenticate with the one-time enrollment token from the
      // installer bundle.  They are not allowed to use bearer-token API access
      // before the operator approves the pending row.
    } else if (request.rfind("POST /control/agent/enroll", 0) == 0) {
      int status = 200;
      const auto body = receive_agent_enrollment(request, client_ip, &status);
      send_http_response(guard.ssl, client_fd, status, body);

      // ── POST /control/trust (NEW) ─────────────────────────────────────────
    } else if (request.rfind("POST /control/trust", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::MANAGE_CLUSTER,
                            "/control/trust");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        const auto b = body_of(request);
        const auto ctrl_id = json_string_field(b, "controller_id");
        const auto action = json_string_field(b, "action");
        if (ctrl_id.empty() || action.empty()) {
          send_http_response(guard.ssl, client_fd, 400,
                             "{\"error\":\"missing fields\"}");
        } else if (action == "approve") {
          tsh::ControllerTrust::trust(ctrl_id);
          send_http_response(guard.ssl, client_fd, 200, "{\"ok\":true}");
        } else if (action == "deny") {
          tsh::ControllerTrust::revoke(ctrl_id);
          send_http_response(guard.ssl, client_fd, 200, "{\"ok\":true}");
        } else {
          send_http_response(guard.ssl, client_fd, 400,
                             "{\"error\":\"invalid action\"}");
        }
      }

    } else if (request.rfind("GET /control/tenants", 0) == 0) {
      auto auth = authorize(request, client_ip, Permission::READ_CLUSTER_STATUS,
                            "/control/tenants");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        send_http_response(guard.ssl, client_fd, 200, tenants_json());
      }

      // ── /exec ─────────────────────────────────────────────────────────────
    } else if (request.rfind("GET /exec", 0) == 0 ||
               request.rfind("POST /exec", 0) == 0) {
      auto auth =
          authorize(request, client_ip, Permission::EXECUTE_COMMAND, "/exec");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else if (controller_api_mode()) {
        publish_security_event(auth, client_ip, "AUTH_DENIED",
                               "EXECUTE_COMMAND", "/exec",
                               "controller API does not dispatch /exec");
        send_http_response(guard.ssl, client_fd, 501,
                           "{\"error\":\"remote_exec_not_available\","
                           "\"detail\":\"controller_api_does_not_dispatch_"
                           "commands\"}");
      } else if (!http_exec_enabled_for(auth)) {
        const bool disabled =
            tsh::Config::read_bool("TSH_DISABLE_HTTP_EXEC", false);
        publish_security_event(auth, client_ip, "AUTH_DENIED",
                               "EXECUTE_COMMAND", "/exec",
                               disabled ? "HTTP /exec disabled for this API"
                                        : "HTTP /exec requires operator/admin "
                                          "token or TSH_ENABLE_HTTP_EXEC=1");
        send_http_response(guard.ssl, client_fd, 403,
                           disabled ? "{\"error\":\"exec_disabled\"}"
                                    : "{\"error\":\"exec_requires_admin\"}");
      } else {
        const std::string cmd = extract_command(request);
        std::string target_agent = extract_agent_target(request);
        if (target_agent.empty() || target_agent == "local")
          target_agent = "local";
        if (target_agent != "local" && !safe_registry_id(target_agent)) {
          send_http_response(guard.ssl, client_fd, 400,
                             "{\"error\":\"invalid_agent_target\"}");
          return;
        }
        if (!target_is_local_agent(target_agent)) {
          publish_security_event(auth, client_ip, "AUTH_DENIED",
                                 "EXECUTE_COMMAND", "/exec",
                                 "remote agent target is not local");
          send_http_response(guard.ssl, client_fd, 501,
                             "{\"error\":\"remote_agent_dispatch_unavailable\"}");
          return;
        }
        target_agent = normalized_local_agent_id(target_agent);
        if (cmd.empty()) {
          send_http_response(guard.ssl, client_fd, 400,
                             "{\"error\":\"missing command parameter\"}");
        } else {
          const std::string req_id = std::to_string(
              std::chrono::steady_clock::now().time_since_epoch().count());

          {
            ExecutionEvent ev;
            ev.type = ExecutionEventType::ExecutionStarted;
            ev.request_id = req_id;
            ev.user = auth.user;
            ev.tenant = auth.tenant;
            ev.client_ip = client_ip;
            ev.command = cmd;
            ev.worker = target_agent;
            ev.state = "running";
            event_bus_->publish(std::move(ev));
          }

          const auto t0 = std::chrono::steady_clock::now();
          const ShellResult shell =
              HttpCommandExecutor::execute_allowed_command(cmd);
          const bool ok = shell.exit_code == 0 && !shell.timed_out;
          const long long dur_ms =
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - t0)
                  .count();

          {
            ExecutionEvent ev;
            ev.type = ok ? ExecutionEventType::ExecutionCompleted
                         : ExecutionEventType::ExecutionFailed;
            ev.request_id = req_id;
            ev.user = auth.user;
            ev.tenant = auth.tenant;
            ev.client_ip = client_ip;
            ev.command = cmd;
            ev.worker = target_agent;
            ev.state = ok ? "completed" : "failed";
            ev.detail = "exit_code=" + std::to_string(shell.exit_code);
            ev.duration_ms = dur_ms;
            event_bus_->publish(std::move(ev));
          }

          metrics_.record_command(ok, std::chrono::milliseconds(dur_ms));
          record_trace(req_id, cmd, auth.user, auth.tenant, ok, dur_ms);

          if (ok) {
            send_http_response(
                guard.ssl, client_fd, 200,
                "{\"ok\":true,\"worker\":\"" + json_escape(target_agent) +
                    "\",\"duration_ms\":" + std::to_string(dur_ms) +
                    ",\"exit_code\":" + std::to_string(shell.exit_code) +
                    ",\"output\":\"" + json_escape(shell.output) + "\"}");
          } else {
            send_http_response(
                guard.ssl, client_fd, 200,
                "{\"ok\":false,\"worker\":\"" + json_escape(target_agent) +
                    "\",\"duration_ms\":" + std::to_string(dur_ms) +
                    ",\"exit_code\":" + std::to_string(shell.exit_code) +
                    ",\"error\":\"" + json_escape(shell.output) + "\"}");
          }
        }
      }

      // ── / (status page) ───────────────────────────────────────────────────
    } else {
      auto auth =
          authorize(request, client_ip, Permission::READ_SYSTEM_METRICS, "/");
      if (!auth.ok) {
        const int code = auth.rate_limited ? 429 : 401;
        const std::string body = auth.rate_limited
                                     ? "{\"error\":\"rate limit exceeded\"}"
                                     : "{\"error\":\"unauthorized\"}";
        send_http_response(guard.ssl, client_fd, code, body);
      } else if (auth.forbidden) {
        send_http_response(guard.ssl, client_fd, 403,
                           "{\"error\":\"forbidden\"}");
      } else {
        std::string json = "{";
        json += "\"commands_ok\":" + std::to_string(metrics_.ok_count()) + ",";
        json += "\"alerts\":0,";
        json += "\"status\":\"ACTIVE\"";
        json += "}";
        send_http_response(guard.ssl, client_fd, 200, json);
      }
    }
    } catch (const std::exception &e) { // FIX: surface route exceptions during enrollment/sync.
      std::cerr << "[HttpApi] request handler exception: " << e.what() << "\n"; // FIX: diagnose silent request drops.
      send_http_response(guard.ssl, client_fd, 500, "{\"error\":\"internal_server_error\"}"); // FIX: client sees a real response.
    } catch (...) { // FIX: catch non-standard route failures.
      std::cerr << "[HttpApi] request handler unknown exception\n"; // FIX: diagnose silent request drops.
      send_http_response(guard.ssl, client_fd, 500, "{\"error\":\"internal_server_error\"}"); // FIX: client sees a real response.
    }
  }

  void serve_loop() {
    while (running_.load()) {
      if (paused_.load(std::memory_order_relaxed)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        continue;
      }
      sockaddr_in client_addr{};
      socklen_t client_len = sizeof(client_addr);
      int client_fd =
          accept(server_fd_, reinterpret_cast<struct sockaddr *>(&client_addr),
                 &client_len);
      if (client_fd < 0) {
        if (!running_.load())
          break;
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
          continue;
        }
        std::cerr << "[HttpApi] accept() error: " << std::strerror(errno)
                  << "\n";
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        continue;
      }

      char client_ip[INET_ADDRSTRLEN] = {};
      inet_ntop(AF_INET, &client_addr.sin_addr, client_ip, INET_ADDRSTRLEN);
      std::string ip(client_ip);
      const int http_io_timeout =
          env_int("TSH_HTTP_IO_TIMEOUT_SEC", 30, 1, 300);
      set_socket_timeout_seconds(client_fd, SO_RCVTIMEO, http_io_timeout);
      set_socket_timeout_seconds(client_fd, SO_SNDTIMEO, http_io_timeout);

      queued_http_requests_.fetch_add(1, std::memory_order_relaxed);
      if (!request_pool_ || !request_pool_->submit([this, client_fd, ip]() {
            queued_http_requests_.fetch_sub(1, std::memory_order_relaxed);
            handle_request(client_fd, ip);
          })) {
        queued_http_requests_.fetch_sub(1, std::memory_order_relaxed);
        std::cerr << "[HttpApi] request pool saturated; dropping connection from "
                  << ip << "\n";
        ::close(client_fd);
      }
    }
  }

  static constexpr int kHttpReadTimeoutMs = 2000;
  static constexpr int kHttpWriteTimeoutMs = 2000;
  static constexpr std::size_t kMaxHttpHeaderBytes = 8192;
  static constexpr std::size_t kMaxHttpRequestBytes = 512 * 1024; // FIX: offline sync payloads can exceed 64 KB.

  std::size_t http_queue_depth() const {
    return queued_http_requests_.load(std::memory_order_relaxed);
  }

  int port_;
  std::string bind_addr_;
  std::string expected_token_;
  int server_fd_ = -1;
  SSL_CTX *tls_ctx_ = nullptr;
  Metrics &metrics_;
  std::chrono::steady_clock::time_point started_at_;
  std::atomic<bool> running_{false};
  std::atomic<bool> paused_{false};
  std::atomic<std::size_t> queued_http_requests_{0};
  std::atomic<std::size_t> active_http_connections_{0};
  mutable std::mutex lifecycle_mutex_;
  std::thread api_thread_;
  std::unique_ptr<ThreadPool> request_pool_;

  ExecutionEventBus owned_event_bus_;
  ExecutionEventBus *event_bus_;

  mutable std::mutex traces_mutex_;
  std::deque<TraceRecord> traces_;
  HttpRateLimiter rate_limiter_;
  std::string admin_token_;
  std::string viewer_token_;

  // ── Connected-client map (updated by Server.cpp via public methods) ───────
  mutable std::mutex connected_mutex_;
  std::unordered_map<std::string, std::string> connected_clients_;

  mutable std::mutex mutation_mutex_;
  MutationPostHandler mutation_post_handler_;
  MutationStatusProvider mutation_status_provider_;

  mutable std::mutex healing_mutex_;
  HealingHistoryProvider healing_history_provider_;

  mutable std::mutex uninstall_mutex_;
  std::shared_ptr<StructuredAuditLogger> uninstall_audit_;
  std::shared_ptr<AgentEnrollment> uninstall_enrollment_;
  std::function<void()> stop_healing_for_uninstall_;
  std::function<void()> stop_mutation_for_uninstall_;

  mutable std::mutex agent_registry_mutex_;
  std::unordered_map<std::string, EnrollmentTicket> enrollment_tickets_;
  std::unordered_map<std::string, AgentRecord> agent_registry_;
  mutable std::mutex sync_mutex_;
  std::unordered_map<std::string, bool> pending_sync_acks_;
  std::unordered_map<std::string, std::deque<std::string>> queued_commands_;
};

} // namespace tsh
