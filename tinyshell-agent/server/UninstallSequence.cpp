#include "UninstallSequence.h"

#include "AgentEnrollment.h"
#include "HttpApi.h"
#include "PtySession.h"
#include "StructuredAuditLogger.h"

#include <climits>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace tsh {
namespace {

void send_progress(const std::shared_ptr<SecureChannel> &channel,
                   const std::string &message) {
  if (!channel)
    return;
  std::vector<std::uint8_t> payload(message.begin(), message.end());
  (void)channel->send_message(payload, SecureChannel::MsgType::COMMAND);
}

void publish_progress(HttpApi *api, const std::string &controller_id,
                      const std::string &message) {
  if (api)
    api->publish_uninstall_progress(controller_id, message);
}

void progress(StructuredAuditLogger &audit, HttpApi *api,
              const std::shared_ptr<SecureChannel> &channel,
              const std::string &controller_id, const std::string &step) {
  audit.log_event(controller_id, "uninstall", step, "started");
  publish_progress(api, controller_id, step);
  send_progress(channel, step + "\n");
}

void remove_all_best_effort(StructuredAuditLogger &audit,
                            const std::string &controller_id,
                            const std::filesystem::path &path,
                            const std::string &step) {
  try {
    const auto count = std::filesystem::remove_all(path);
    audit.log_event(controller_id, "uninstall", step + " count=" +
                                           std::to_string(count),
                    "ok");
  } catch (const std::filesystem::filesystem_error &e) {
    audit.log_event(controller_id, "uninstall",
                    step + " error=" + e.what(), "error");
  }
}

void remove_file_best_effort(StructuredAuditLogger &audit,
                             const std::string &controller_id,
                             const std::filesystem::path &path,
                             const std::string &step) {
  std::error_code ec;
  const bool removed = std::filesystem::remove(path, ec);
  if (ec) {
    audit.log_event(controller_id, "uninstall",
                    step + " error=" + ec.message(), "error");
  } else {
    audit.log_event(controller_id, "uninstall",
                    step + " removed=" + (removed ? "true" : "false"), "ok");
  }
}

void remove_all_quiet(const std::filesystem::path &path) noexcept {
  std::error_code ec;
  std::filesystem::remove_all(path, ec);
}

int run_systemctl_daemon_reload() {
  const char *candidates[] = {"/bin/systemctl", "/usr/bin/systemctl"};
  const char *systemctl_path = nullptr;
  for (const char *candidate : candidates) {
    if (access(candidate, X_OK) == 0) {
      systemctl_path = candidate;
      break;
    }
  }
  if (!systemctl_path)
    return 127;

  const pid_t pid = fork();
  if (pid < 0)
    return -1;
  if (pid == 0) {
    char daemon_reload[] = "daemon-reload";
    char *const argv[] = {const_cast<char *>(systemctl_path),
                          daemon_reload, nullptr};
    execv(systemctl_path, argv);
    _exit(127);
  }

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno == EINTR)
      continue;
    return -1;
  }
  if (WIFEXITED(status))
    return WEXITSTATUS(status);
  if (WIFSIGNALED(status))
    return 128 + WTERMSIG(status);
  return -1;
}

} // namespace

void run_uninstall_sequence(StructuredAuditLogger &audit,
                            AgentEnrollment &enrollment, HttpApi *api,
                            const std::string &controller_id) {
  run_uninstall_sequence(audit, enrollment, api, controller_id, nullptr);
}

void run_uninstall_sequence(StructuredAuditLogger &audit,
                            AgentEnrollment &enrollment, HttpApi *api,
                            const std::string &controller_id,
                            std::shared_ptr<SecureChannel> channel) {
  progress(audit, api, channel, controller_id, "STEP:sync_telemetry");
  enrollment.sync_final();

  progress(audit, api, channel, controller_id, "STEP:close_pty");
  PtySession::close_all_sessions();

  progress(audit, api, channel, controller_id, "STEP:stop_http");
  if (api)
    api->stop();

  progress(audit, api, channel, controller_id, "STEP:stop_enrollment");
  enrollment.stop();

  progress(audit, api, channel, controller_id, "STEP:stop_healing");
  if (api)
    api->stop_healing_for_uninstall();

  progress(audit, api, channel, controller_id, "STEP:stop_mutation");
  if (api)
    api->stop_mutation_for_uninstall();

  progress(audit, api, channel, controller_id, "STEP:remove_binary");
  char exe_path[PATH_MAX] = {};
  const ssize_t n = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
  if (n > 0) {
    exe_path[n] = '\0';
    remove_file_best_effort(audit, controller_id, exe_path, "remove_binary");
  } else {
    audit.log_event(controller_id, "uninstall", "remove_binary readlink_failed",
                    "error");
  }

  progress(audit, api, channel, controller_id, "STEP:remove_config");
  remove_all_best_effort(audit, controller_id, "/etc/tsh/", "remove_config");

  progress(audit, api, channel, controller_id, "STEP:remove_systemd");
  remove_file_best_effort(audit, controller_id,
                          "/etc/systemd/system/tsh-agent.service",
                          "remove_systemd");

  progress(audit, api, channel, controller_id, "STEP:daemon_reload");
  const int daemon_reload_rc = run_systemctl_daemon_reload();
  if (daemon_reload_rc != 0) {
    audit.log_event(controller_id, "uninstall",
                    "daemon_reload rc=" + std::to_string(daemon_reload_rc),
                    "error");
  } else {
    audit.log_event(controller_id, "uninstall", "daemon_reload", "ok");
  }

  progress(audit, api, channel, controller_id, "STEP:remove_home");
  const char *home = std::getenv("HOME");
  if (home && std::string(home).size() > 0) {
    const std::filesystem::path home_path(home);
    if (home_path == std::filesystem::path("/var/lib/tsh-agent")) {
      remove_all_best_effort(audit, controller_id, home_path, "remove_home");
    } else {
      remove_all_best_effort(audit, controller_id, home_path / ".tsh/",
                             "remove_home");
    }
  } else {
    audit.log_event(controller_id, "uninstall", "remove_home HOME_unset",
                    "error");
  }

  progress(audit, api, channel, controller_id, "STEP:flush_logs");
  audit.flush_and_close();

  publish_progress(api, controller_id, "REMOVAL_COMPLETE");
  send_progress(channel, "REMOVAL_COMPLETE\n");
  remove_all_quiet("/var/log/tsh/");

  std::exit(0);
}

} // namespace tsh
