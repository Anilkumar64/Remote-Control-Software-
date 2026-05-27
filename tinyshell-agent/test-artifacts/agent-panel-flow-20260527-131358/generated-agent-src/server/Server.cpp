#include "Server.h"
#include "../common/Parser.h"
#include "../common/SecureChannel.h"
#include "../common/transport/TcpTransport.h"
#include "../config/tsh_config.h"
#include "AgentIdentity.h"
#include "AgentEnrollment.h"
#include "CapabilityManager.h"
#include "ControllerTrust.h"
#include "ExecutionEventBus.h"
#include "ExecutionGuard.h"
#include "HttpApi.h"
#include "Metrics.h"
#include "MutationGene.h"
#include "Pipeline.h"
#include "PipelineValidator.h"
#include "PtySession.h"
#include "RiskScorer.h"
#include "SelfHealingEngine.h"
#if TSH_ENABLE_ROOTSHELL
#include "RootShell.h"
#endif
#include "StructuredAuditLogger.h"
#include "ThreadPool.h"
#include "UninstallSequence.h"
#include <arpa/inet.h>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <fcntl.h>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unordered_map>
#include <utility>
#include <unistd.h>

namespace {

std::atomic<bool> g_running{true};
std::atomic<int> g_server_fd{-1};
std::atomic<bool> g_shutdown_complete{false};
std::atomic<int> g_active_pty_sessions{0};
std::mutex g_tcp_client_mutex;
std::unordered_map<std::string, int> g_tcp_clients_by_ip;
constexpr const char *kHelloPrefix = "controller-hello ";
constexpr const char *kRegisterPrefix = "register ";
std::mutex g_reg_mutex;
struct RegistrationFailureBucket {
  int count = 0;
  std::chrono::steady_clock::time_point last_seen;
};
std::unordered_map<std::string, RegistrationFailureBucket> g_reg_failures;
std::multimap<std::chrono::steady_clock::time_point, std::string>
    g_reg_failure_order;
constexpr int kMaxRegAttempts = 5;
constexpr std::size_t kMaxRegFailureEntries = 8192;
constexpr auto kRegFailureTtl = std::chrono::hours(1);

std::string trim_copy(std::string value) {
  while (!value.empty() &&
         (value.back() == ' ' || value.back() == '\t' ||
          value.back() == '\n' || value.back() == '\r')) {
    value.pop_back();
  }
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
    value.erase(value.begin());
  return value;
}

std::string parse_hello_controller_id(const std::string &cmd) {
  std::string first_line = cmd.substr(std::strlen(kHelloPrefix));
  const auto line_end = first_line.find_first_of("\r\n");
  if (line_end != std::string::npos)
    first_line = first_line.substr(0, line_end);
  return trim_copy(first_line);
}

std::string parse_bearer_token_from_command(const std::string &cmd) {
  constexpr const char *needle = "Authorization:";
  const auto pos = cmd.find(needle);
  if (pos == std::string::npos)
    return {};
  const auto line_end = cmd.find_first_of("\r\n", pos);
  std::string line = cmd.substr(pos, line_end == std::string::npos
                                         ? std::string::npos
                                         : line_end - pos);
  line = trim_copy(line.substr(std::strlen(needle)));
  constexpr const char *prefix = "Bearer ";
  if (line.rfind(prefix, 0) != 0)
    return {};
  return trim_copy(line.substr(std::strlen(prefix)));
}

int env_int(const char *name, int fallback, int min_value, int max_value) {
  if (const char *raw = std::getenv(name)) {
    try {
      return std::clamp(std::stoi(raw), min_value, max_value);
    } catch (...) {
    }
  }
  return fallback;
}

bool registration_is_blocked_locked(const std::string &client_ip,
                                    std::chrono::steady_clock::time_point now) {
  const auto it = g_reg_failures.find(client_ip);
  if (it == g_reg_failures.end())
    return false;
  if (now - it->second.last_seen > kRegFailureTtl) {
    g_reg_failures.erase(it);
    for (auto order_it = g_reg_failure_order.begin();
         order_it != g_reg_failure_order.end(); ++order_it) {
      if (order_it->second == client_ip) {
        g_reg_failure_order.erase(order_it);
        break;
      }
    }
    return false;
  }
  return it->second.count >= kMaxRegAttempts;
}

void prune_registration_failures_locked(
    std::chrono::steady_clock::time_point now) {
  while (!g_reg_failure_order.empty()) {
    const auto it = g_reg_failure_order.begin();
    if (now - it->first <= kRegFailureTtl)
      break;
    g_reg_failures.erase(it->second);
    g_reg_failure_order.erase(it);
  }

  while (g_reg_failures.size() >= kMaxRegFailureEntries) {
    if (g_reg_failure_order.empty())
      break;
    auto oldest = g_reg_failure_order.begin();
    g_reg_failures.erase(oldest->second);
    g_reg_failure_order.erase(oldest);
  }
}

void erase_registration_order_locked(const std::string &client_ip) {
  const auto it = g_reg_failures.find(client_ip);
  if (it == g_reg_failures.end())
    return;
  auto range = g_reg_failure_order.equal_range(it->second.last_seen);
  for (auto order_it = range.first; order_it != range.second; ++order_it) {
    if (order_it->second == client_ip) {
      g_reg_failure_order.erase(order_it);
      return;
    }
  }
}

std::chrono::steady_clock::time_point insert_registration_order_locked(
    std::chrono::steady_clock::time_point when, const std::string &client_ip) {
  g_reg_failure_order.emplace(when, client_ip);
  return when;
}

bool reserve_registration_attempt(const std::string &client_ip) {
  std::lock_guard<std::mutex> lk(g_reg_mutex);
  const auto now = std::chrono::steady_clock::now();
  prune_registration_failures_locked(now);
  if (registration_is_blocked_locked(client_ip, now))
    return false;

  erase_registration_order_locked(client_ip);
  auto &bucket = g_reg_failures[client_ip];
  bucket.count = std::min(bucket.count + 1, kMaxRegAttempts);
  bucket.last_seen = insert_registration_order_locked(now, client_ip);
  return true;
}

void clear_registration_failures(const std::string &client_ip) {
  std::lock_guard<std::mutex> lk(g_reg_mutex);
  erase_registration_order_locked(client_ip);
  g_reg_failures.erase(client_ip);
}

std::string peer_ip_from_fd(int fd) {
  sockaddr_in peer{};
  socklen_t len = sizeof(peer);
  if (getpeername(fd, reinterpret_cast<sockaddr *>(&peer), &len) != 0)
    return {};

  char buf[INET_ADDRSTRLEN] = {};
  if (!inet_ntop(AF_INET, &peer.sin_addr, buf, INET_ADDRSTRLEN))
    return {};
  return buf;
}

bool reserve_tcp_client_ip(const std::string &client_ip, int limit) {
  if (client_ip.empty())
    return true;
  std::lock_guard<std::mutex> lock(g_tcp_client_mutex);
  int &count = g_tcp_clients_by_ip[client_ip];
  if (count >= limit)
    return false;
  ++count;
  return true;
}

void release_tcp_client_ip(const std::string &client_ip) {
  if (client_ip.empty())
    return;
  std::lock_guard<std::mutex> lock(g_tcp_client_mutex);
  const auto it = g_tcp_clients_by_ip.find(client_ip);
  if (it == g_tcp_clients_by_ip.end())
    return;
  if (--it->second <= 0)
    g_tcp_clients_by_ip.erase(it);
}

void set_socket_timeout_seconds(int fd, int opt, int seconds) {
  timeval tv{};
  tv.tv_sec = seconds;
  tv.tv_usec = 0;
  setsockopt(fd, SOL_SOCKET, opt, &tv, sizeof(tv));
}

void close_server_socket() {
  const int fd = g_server_fd.exchange(-1);
  if (fd >= 0)
    close(fd);
}

void handle_signal(int) {
  g_running.store(false);
  close_server_socket();
}

void request_graceful_shutdown() {
  g_running.store(false);
  close_server_socket();
}

int max_pty_sessions() {
  return env_int("TSH_MAX_PTY_SESSIONS", 50, 1, 100000);
}

std::string run_shell_on_dedicated_thread(std::function<std::string()> task) {
  const int previous = g_active_pty_sessions.fetch_add(1);
  if (previous >= max_pty_sessions()) {
    g_active_pty_sessions.fetch_sub(1);
    return "Max concurrent shell sessions reached";
  }

  std::unique_ptr<void, void (*)(void *)> slot(
      reinterpret_cast<void *>(1),
      [](void *) { g_active_pty_sessions.fetch_sub(1); });
  try {
    return task();
  } catch (const std::exception &ex) {
    return std::string("PTY session error: ") + ex.what();
  } catch (...) {
    return "PTY session error: unknown exception";
  }
}

} // namespace

Server::Server(int port) : port_(port) {}

void Server::set_executable_path(std::string path) {
  executable_path_ = std::move(path);
}

void Server::handle_client(int client_fd, std::string client_ip,
                           tsh::Metrics &metrics,
                           tsh::ExecutionEventBus &event_bus,
                           std::shared_ptr<tsh::StructuredAuditLogger>
                               audit_logger_ref,
                           std::shared_ptr<tsh::HttpApi> http_api,
                           std::shared_ptr<tsh::AgentEnrollment>
                               enrollment_ref) {
  metrics.connection_opened();
  std::unique_ptr<std::string, void (*)(std::string *)> ip_reservation(
      new std::string(std::move(client_ip)), [](std::string *ip) {
        release_tcp_client_ip(*ip);
        delete ip;
      });
  if (!audit_logger_ref || !enrollment_ref) {
    metrics.connection_closed();
    close(client_fd);
    return;
  }
  auto &audit_logger = *audit_logger_ref;
  auto &enrollment = *enrollment_ref;

  // auto-close fd when we leave this function
  std::unique_ptr<int, void (*)(int *)> fd_guard(new int(client_fd),
                                                 [](int *fd) {
                                                   if (*fd >= 0)
                                                     close(*fd);
                                                   delete fd;
                                                 });

  std::string controller_id; // filled in after controller-hello
  if (ip_reservation->empty())
    *ip_reservation = peer_ip_from_fd(client_fd);
  const std::string &client_ip_ref = *ip_reservation;

  try {
    const int io_timeout = env_int("TSH_TCP_IO_TIMEOUT_SEC", 30, 1, 3600);
    set_socket_timeout_seconds(client_fd, SO_RCVTIMEO, io_timeout);
    set_socket_timeout_seconds(client_fd, SO_SNDTIMEO, io_timeout);

    auto transport = std::make_unique<TcpTransport>(client_fd);
    *fd_guard = -1; // transport owns the fd now
    auto sc = std::make_shared<SecureChannel>(std::move(transport));

    // --- handshake ---
    if (!sc->handshake(SecureChannel::Mode::SERVER)) {
      std::cout << "[Server] Handshake failed — client dropped\n";
      metrics.connection_closed();
      return;
    }
    std::cout << "[Server] Handshake OK\n";

    // publish connection event so the GUI sees it immediately
    {
      tsh::ExecutionEvent ev;
	      ev.type = tsh::ExecutionEventType::ClientConnected;
	      ev.client_ip = client_ip_ref;
      ev.state = "connected";
      event_bus.publish(std::move(ev));
    }

    bool trusted = false;
    std::string auth_token;

    // --- command loop ---
    while (g_running.load()) {
      const auto command_started = std::chrono::steady_clock::now();
      std::vector<uint8_t> msg;
      SecureChannel::MsgType msg_type;

      pollfd idle_poll{};
      idle_poll.fd = sc->raw_fd();
      idle_poll.events = POLLIN;
      const int idle_rc = poll(&idle_poll, 1, io_timeout * 1000);
      if (idle_rc <= 0) {
        if (idle_rc == 0)
          std::cout << "[Server] Client idle timeout\n";
        break;
      }
      if (!sc->receive_message(msg, msg_type))
        break;

      std::string response;
      bool ok = false;
      bool close_after_response = false;

      if (msg_type == SecureChannel::MsgType::COMMAND) {
        const std::string cmd(msg.begin(), msg.end());

        // ---- identity handshake ----
        if (cmd.rfind(kHelloPrefix, 0) == 0) {
          controller_id = parse_hello_controller_id(cmd);
          auth_token = parse_bearer_token_from_command(cmd);
          trusted = tsh::ControllerTrust::is_trusted(controller_id);
          response = "Controller: " + controller_id + "\n";
          response += trusted ? "Trust: registered\n" : "Trust: unregistered\n";
          ok = true;

          // Register in the connected-clients map so /control/connected works
          if (http_api)
	            http_api->set_client_connected(controller_id, client_ip_ref);

          // tell the GUI who connected
          tsh::ExecutionEvent ev;
          ev.type = tsh::ExecutionEventType::Authenticated;
          ev.user = controller_id;
	          ev.client_ip = client_ip_ref;
          ev.state = trusted ? "trusted" : "unregistered";
          event_bus.publish(std::move(ev));

          // ---- registration ----
        } else if (cmd.rfind(kRegisterPrefix, 0) == 0) {
          if (controller_id.empty()) {
            response = "Send controller-hello first\n";
            close_after_response = true;
	          } else if (!reserve_registration_attempt(client_ip_ref)) {
	            audit_logger.log_event("system", "register_blocked", client_ip_ref,
	                                   "brute_force");
            response = "Too many failed attempts. Connection closed.\n";
            close_after_response = true;
          } else {
            const auto meta = tsh::AgentIdentity::load_metadata();
            const auto code = cmd.substr(std::strlen(kRegisterPrefix));
            if (code != meta.pairing_code) {
              response = "Registration denied: wrong pairing code\n";
            } else if (tsh::ControllerTrust::is_trusted(controller_id)) {
	              clear_registration_failures(client_ip_ref);
              trusted = true;
              response = "Already registered\n";
            } else if (tsh::ControllerTrust::approve_interactively(
                           controller_id, meta.agent_id)) {
              tsh::ControllerTrust::trust(controller_id);
	              clear_registration_failures(client_ip_ref);
              trusted = true;
              audit_logger.log_event("system", "register", controller_id, "ok");
              response = "Registration approved\n";
            } else {
              audit_logger.log_event("system", "register", controller_id,
                                     "denied");
              response = "Registration denied\n";
            }
          }
          ok = trusted;

          // ---- agent-info ----
        } else if (controller_id.empty()) {
          response = "Send controller-hello first\n";
          close_after_response = true;

          // ---- agent-info ----
        } else if (cmd == "agent-info") {
          response = tsh::AgentIdentity::format_json(
              tsh::AgentIdentity::load_metadata());
          ok = true;

          // ---- pairing-code ----
	        } else if (cmd == "pairing-code") {
	          const bool admin =
	              http_api && http_api->bearer_token_has_admin_role(auth_token);
	          if (!trusted) {
	            response = "Forbidden: pairing code requires trusted admin controller\n";
	          } else if (!admin) {
	            response = "Forbidden: pairing code requires admin bearer token\n";
	          } else {
            const auto meta = tsh::AgentIdentity::load_metadata();
            response = "Pairing code: " + meta.pairing_code + "\n";
            response += "Agent ID: " + meta.agent_id + "\n";
            ok = true;
          }

          // ---- not trusted yet ----
        } else if (!trusted) {
          response = "Not registered. Run: register <pairing-code>\n";

          // ---- graceful exit ----
        } else if (cmd == "exit") {
          response = "Bye\n";
          ok = true;
          close_after_response = true;

          // ---- clean uninstall ----
        } else if (cmd == "uninstall") {
          const bool admin =
              http_api && http_api->bearer_token_has_admin_role(auth_token);
          if (!admin) {
            response = "Forbidden: uninstall requires admin bearer token\n";
          } else {
            audit_logger.log_event(controller_id, "uninstall",
                                   "remote_removal", "started");
            response = "UNINSTALL_STARTED\n";
            std::vector<uint8_t> resp_bytes(response.begin(), response.end());
            (void)sc->send_message(resp_bytes,
                                   SecureChannel::MsgType::COMMAND);
            std::thread([audit_logger_ref, enrollment_ref, http_api,
                         controller_id, sc]() {
              tsh::run_uninstall_sequence(*audit_logger_ref, *enrollment_ref,
                                          http_api.get(), controller_id, sc);
            }).detach();
            metrics.record_command(true,
                                   std::chrono::duration_cast<
                                       std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() -
                                       command_started));
            if (http_api && !controller_id.empty())
              http_api->set_client_disconnected(controller_id);
            metrics.connection_closed();
            return;
          }

          // ---- emergency ejection ----
        } else if (cmd == "forcekill") {
          const bool admin =
              http_api && http_api->bearer_token_has_admin_role(auth_token);
          if (!admin) {
            response = "Forbidden: forcekill requires admin bearer token\n";
          } else {
            audit_logger.log_event(controller_id, "forcekill",
                                   "emergency_ejection", "ok");
            response = "FORCEKILL\n";
            std::vector<uint8_t> resp_bytes(response.begin(), response.end());
            (void)sc->send_message(resp_bytes,
                                   SecureChannel::MsgType::COMMAND);
            enrollment.sync_forcekill();
            request_graceful_shutdown();
            std::thread([audit_logger_ref]() {
              const auto deadline =
                  std::chrono::steady_clock::now() + std::chrono::seconds(5);
              while (!g_shutdown_complete.load(std::memory_order_acquire) &&
                     std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
              }
              if (!g_shutdown_complete.load(std::memory_order_acquire)) {
                audit_logger_ref->log_event("system", "forcekill_timeout",
                                            "graceful_shutdown", "exit");
                ::exit(0);
              }
            }).detach();
            response.clear();
            close_after_response = true;
            ok = true;
          }

          // ---- shell session ----
        } else if (cmd == "shell") {
          response = run_shell_on_dedicated_thread(
              [sc, audit_logger_ref]() {
                return tsh::PtySession::run(*sc, *audit_logger_ref);
              });
          ok = response.empty();
          if (ok) {
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - command_started);
            metrics.record_command(true, elapsed);
            continue;
          }

          // ---- root shell session ----
        } else if (cmd == "rootshell") {
#if TSH_ENABLE_ROOTSHELL
          const bool admin =
              http_api && http_api->bearer_token_has_admin_role(auth_token);
          if (!trusted) {
            response = "Forbidden: rootshell requires trusted controller\n";
          } else if (!admin) {
            response = "Forbidden: rootshell requires admin bearer token\n";
          } else {
            response = run_shell_on_dedicated_thread(
                [sc, audit_logger_ref, controller_id]() {
                  return tsh::RootShell::run(*sc, *audit_logger_ref,
                                             controller_id);
                });
            ok = response.empty();
            if (ok) {
              const auto elapsed =
                  std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - command_started);
              metrics.record_command(true, elapsed);
              continue;
            }
          }
#else
          response = "RootShell support is not enabled in this build\n";
#endif

          // ---- normal command ----
        } else {
          const int risk_threshold =
              tsh::Config::read_int("TSH_RISK_THRESHOLD", 70, 0, 100);
          std::shared_ptr<tsh::AstNode> ast;
          try {
            ast = tsh::Parser::parse_pipeline(cmd);
          } catch (const std::exception &e) {
            response = std::string("Empty or invalid command: ") + e.what() +
                       "\n";
          }
          if (ast) {
            tsh::PipelineValidator validator;
            validator.validate(ast);

            const int risk = tsh::RiskScorer::calculate_score(ast);
            if (risk >= risk_threshold) {
              audit_logger.log_event(controller_id, "exec_blocked",
                                     cmd + " risk=" + std::to_string(risk),
                                     "denied");
              tsh::ExecutionEvent ev;
              ev.type = tsh::ExecutionEventType::SecurityViolation;
              ev.user = controller_id;
	              ev.client_ip = client_ip_ref;
              ev.command = cmd;
              ev.state = "risk_blocked";
              ev.detail = "risk=" + std::to_string(risk);
              ev.result = "denied";
              event_bus.publish(std::move(ev));
              response =
                  "Command blocked: risk score " + std::to_string(risk) + "\n";
            } else {
              audit_logger.log_event(controller_id, "exec", cmd, "started");

              // tell dashboard command is running
              {
                tsh::ExecutionEvent ev;
                ev.type = tsh::ExecutionEventType::ExecutionStarted;
                ev.user = controller_id;
	                ev.client_ip = client_ip_ref;
                ev.command = cmd;
                ev.worker = "local";
                ev.state = "running";
                event_bus.publish(std::move(ev));
              }

              const int timeout_ms = tsh::Config::read_int(
                  "TSH_EXEC_TIMEOUT_MS", 5000, 100, 30000);
              const auto t0 = std::chrono::steady_clock::now();
              response = tsh::ExecutionGuard::execute_with_timeout(
                  std::chrono::milliseconds(timeout_ms),
                  [ast](std::shared_ptr<std::atomic<pid_t>> child_pid) {
                    return tsh::Executor::execute(ast, std::move(child_pid));
                  });
              const auto elapsed =
                  std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0);

              if (response.empty())
                response = "OK (no output)\n";
              else if (response.back() != '\n')
                response += '\n';
              ok = true;

              audit_logger.log_event(controller_id, "exec", cmd, "done");

              // tell dashboard command finished
              {
                tsh::ExecutionEvent ev;
                ev.type = tsh::ExecutionEventType::ExecutionCompleted;
                ev.user = controller_id;
	                ev.client_ip = client_ip_ref;
                ev.command = cmd;
                ev.worker = "local";
                ev.state = "completed";
                ev.duration_ms = elapsed.count();
                event_bus.publish(std::move(ev));
              }
            }
          } else {
            if (response.empty())
              response = "Empty or invalid command\n";
          }
        }

      } else {
        response = "Unsupported message type\n";
      }

      if (!response.empty() && response.back() != '\n')
        response += '\n';

      const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - command_started);
      metrics.record_command(ok, elapsed);

      std::vector<uint8_t> resp_bytes(response.begin(), response.end());
      if (!sc->send_message(resp_bytes, SecureChannel::MsgType::COMMAND))
        break;
      if (close_after_response)
        break;
    }

  } catch (const std::exception &e) {
    std::cerr << "[Server] Client error: " << e.what() << "\n";
  }

  // Remove from connected-client map on any exit path
  if (http_api && !controller_id.empty())
    http_api->set_client_disconnected(controller_id);

  metrics.connection_closed();
  std::cout << "[Server] Client disconnected\n";
}

void Server::run() {
  g_shutdown_complete.store(false, std::memory_order_release);
  const auto cfg = tsh::Config::load_from_env();
  cfg.require_server_secrets();

  std::signal(SIGINT, handle_signal);
  std::signal(SIGTERM, handle_signal);
  std::signal(SIGPIPE, SIG_IGN);
  std::signal(SIGUSR1, SIG_IGN);
  std::signal(SIGUSR2, SIG_IGN);
  std::signal(SIGHUP, SIG_IGN);
  std::error_code log_dir_error;
  std::filesystem::create_directories("/var/log/tsh", log_dir_error);
  if (log_dir_error) {
    std::cerr << "[Server] Warning: could not create /var/log/tsh: "
              << log_dir_error.message() << "\n";
  }

  // --- create TCP socket ---
  int server_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (server_fd < 0) {
    std::cerr << "[Server] socket() failed: " << strerror(errno) << "\n";
    return;
  }
  g_server_fd.store(server_fd);

  int opt = 1;
  setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(cfg.server_port);
  if (inet_pton(AF_INET, cfg.server_bind_addr.c_str(), &addr.sin_addr) != 1) {
    std::cerr << "[Server] Invalid bind address: " << cfg.server_bind_addr
              << "\n";
    close_server_socket();
    return;
  }

  if (bind(server_fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0) {
    std::cerr << "[Server] bind() failed: " << strerror(errno) << "\n";
    close_server_socket();
    return;
  }

  if (listen(server_fd, 64) < 0) {
    std::cerr << "[Server] listen() failed: " << strerror(errno) << "\n";
    close_server_socket();
    return;
  }

  // non-blocking so SIGTERM can break the accept loop
  const int flags = fcntl(server_fd, F_GETFL, 0);
  if (flags >= 0)
    fcntl(server_fd, F_SETFL, flags | O_NONBLOCK);

  // --- core objects ---
  tsh::Metrics metrics;
  auto event_bus = std::make_shared<tsh::ExecutionEventBus>();
  auto audit_logger =
      std::make_shared<tsh::StructuredAuditLogger>(cfg.audit_log_path);
  const int tcp_workers = env_int("TSH_TCP_WORKERS",
                                  std::max(2u, std::thread::hardware_concurrency()),
                                  2, 100000);
  tsh::ThreadPool pool(static_cast<std::size_t>(tcp_workers));
  const int max_tcp_clients =
      env_int("TSH_MAX_TCP_CLIENTS", 256, 1, 100000);
  const int max_tcp_clients_per_ip =
      env_int("TSH_MAX_TCP_CLIENTS_PER_IP", 32, 1, 100000);

  // HttpApi serves the GUI dashboard
  auto api = std::make_shared<tsh::HttpApi>(cfg.http_port, cfg.api_bind_addr,
                                            cfg.api_token, metrics,
                                            event_bus.get());
  api->start();
  auto enrollment = std::make_shared<tsh::AgentEnrollment>(metrics);
  enrollment->set_event_bus(event_bus.get());
  enrollment->set_audit_logger(audit_logger.get());
  enrollment->start();
  tsh::SelfHealingEngine healing_engine;
  healing_engine.set_executable_path(executable_path_.c_str());
  tsh::MutationGene mutation_gene;
  api->set_uninstall_dependencies(
      audit_logger, enrollment, [&healing_engine]() { healing_engine.stop(); },
      [&mutation_gene]() { mutation_gene.stop(); });

  mutation_gene.start(event_bus, audit_logger, api, enrollment);
  healing_engine.start(api, enrollment, audit_logger, event_bus);

  // print startup info
  const auto meta = tsh::AgentIdentity::load_metadata();
  std::cout << "[TinyShell] Agent ID:     " << meta.agent_id << "\n"
            << "[TinyShell] TCP:          " << cfg.server_bind_addr << ":"
            << cfg.server_port << "\n"
            << "[TinyShell] HTTP API:     " << cfg.api_bind_addr << ":"
            << cfg.http_port << "\n"
            << "[TinyShell] Ready.\n";
  if (std::getenv("TSH_PRINT_PAIRING_CODE")) {
    std::cout << "[TinyShell] Pairing code: " << meta.pairing_code << "\n";
  }

  // --- accept loop ---
  while (g_running.load()) {
    sockaddr_in client_addr{};
    socklen_t client_len = sizeof(client_addr);
    int client_fd = accept(
        server_fd, reinterpret_cast<sockaddr *>(&client_addr), &client_len);
    if (client_fd < 0) {
      if (!g_running.load())
        break;
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        continue;
      }
      std::cerr << "[Server] accept() error: " << strerror(errno) << "\n";
      continue;
    }

    char ip_buf[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &client_addr.sin_addr, ip_buf, INET_ADDRSTRLEN);
    std::cout << "[Server] New connection from " << ip_buf << "\n";

    if (metrics.active_connections() >= max_tcp_clients) {
      std::cerr << "[Server] Rejecting " << ip_buf
                << ": active TCP client limit reached (" << max_tcp_clients
                << ")\n";
      close(client_fd);
      continue;
    }

    const std::string client_ip(ip_buf);
    if (!reserve_tcp_client_ip(client_ip, max_tcp_clients_per_ip)) {
      std::cerr << "[Server] Rejecting " << ip_buf
                << ": per-IP TCP client limit reached ("
                << max_tcp_clients_per_ip << ")\n";
      close(client_fd);
      continue;
    }

    if (!pool.submit(
            [client_fd, client_ip, &metrics, event_bus, audit_logger, api,
             enrollment]() {
              Server::handle_client(client_fd, client_ip, metrics, *event_bus,
                                    audit_logger, api, enrollment);
            })) {
      // pool saturated — reject cleanly
      const char *busy = "Server busy, try again\n";
      send(client_fd, busy, strlen(busy), 0);
      close(client_fd);
      release_tcp_client_ip(client_ip);
    }
  }

  g_running.store(false);
  healing_engine.stop();
  mutation_gene.stop();
  pool.shutdown();
  if (metrics.active_connections() != 0) {
    std::cerr << "[Server] Warning: active connection counter is "
              << metrics.active_connections()
              << " after TCP worker shutdown\n";
  }
  api->stop(); // FIX: drain HTTP reachout handlers before stopping enrollment.
  enrollment->stop(); // FIX: avoid shutdown waiting on worker-triggered reconnect paths.
  close_server_socket();
  g_shutdown_complete.store(true, std::memory_order_release);
  std::cout << "[Server] Shutdown complete\n";
}
