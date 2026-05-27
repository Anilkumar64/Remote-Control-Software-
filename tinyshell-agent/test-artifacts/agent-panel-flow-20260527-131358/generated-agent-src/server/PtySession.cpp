#include "PtySession.h"

#ifdef __linux__
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <pty.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#endif

#include <mutex>

namespace tsh {

#ifdef __linux__
namespace {

std::mutex g_pty_sessions_mutex;
std::vector<PtySession *> g_pty_sessions;

int pty_timeout_seconds() {
  if (const char *raw = std::getenv("TSH_PTY_TIMEOUT_SEC")) {
    try {
      const int parsed = std::stoi(raw);
      if (parsed > 0) {
        return parsed;
      }
    } catch (...) {
    }
  }
  return 3600;
}

void terminate_child(pid_t child_pid, int signal_number) {
  if (child_pid <= 0) {
    return;
  }
  if (::kill(-child_pid, signal_number) != 0) {
    (void)::kill(child_pid, signal_number);
  }
}

void wait_for_child(pid_t child_pid) {
  if (child_pid <= 0) {
    return;
  }

  int status = 0;
  for (int i = 0; i < 20; ++i) {
    const pid_t rc = ::waitpid(child_pid, &status, WNOHANG);
    if (rc == child_pid || (rc < 0 && errno == ECHILD)) {
      return;
    }
    terminate_child(child_pid, SIGTERM);
    usleep(50000);
  }

  terminate_child(child_pid, SIGKILL);
  (void)::waitpid(child_pid, &status, 0);
}

bool write_all(int fd, const std::vector<uint8_t> &payload) {
  std::size_t written = 0;
  while (written < payload.size()) {
    const ssize_t n =
        ::write(fd, payload.data() + written, payload.size() - written);
    if (n > 0) {
      written += static_cast<std::size_t>(n);
      continue;
    }
    if (n < 0 && errno == EINTR) {
      continue;
    }
    return false;
  }
  return true;
}

std::string truncate_for_audit(const std::vector<uint8_t> &payload) {
  const std::size_t size = std::min<std::size_t>(payload.size(), 500);
  return std::string(payload.begin(), payload.begin() + size);
}

} // namespace
#endif

PtySession::PtySession() = default;

PtySession::PtySession(int child_pid) : child_pid_(child_pid) {
#ifdef __linux__
  std::lock_guard<std::mutex> lock(g_pty_sessions_mutex);
  g_pty_sessions.push_back(this);
#else
  (void)child_pid;
#endif
}

PtySession::~PtySession() {
#ifdef __linux__
  std::lock_guard<std::mutex> lock(g_pty_sessions_mutex);
  g_pty_sessions.erase(
      std::remove(g_pty_sessions.begin(), g_pty_sessions.end(), this),
      g_pty_sessions.end());
#endif
}

void PtySession::close() {
#ifdef __linux__
  terminate_child(static_cast<pid_t>(child_pid_), SIGTERM);
#endif
}

void PtySession::close_all_sessions() {
#ifdef __linux__
  std::vector<PtySession *> sessions;
  {
    std::lock_guard<std::mutex> lock(g_pty_sessions_mutex);
    sessions = g_pty_sessions;
  }
  for (PtySession *session : sessions) {
    if (session) {
      session->close();
    }
  }
#endif
}

std::string PtySession::run(SecureChannel &sc,
                            StructuredAuditLogger &audit_logger) {
#ifndef __linux__
  (void)sc;
  (void)audit_logger;
  return "PTY sessions not supported on this platform";
#else
  int master_fd = -1;
  const pid_t child_pid = forkpty(&master_fd, nullptr, nullptr, nullptr);
  if (child_pid < 0) {
    return std::string("forkpty failed: ") + std::strerror(errno);
  }

  if (child_pid == 0) {
    execl("/bin/bash", "/bin/bash", static_cast<char *>(nullptr));
    _exit(1);
  }

  PtySession active_session(static_cast<int>(child_pid));

  const int sc_fd = sc.raw_fd();
  const auto timeout = std::chrono::seconds(pty_timeout_seconds());
  auto last_activity = std::chrono::steady_clock::now();
  std::vector<uint8_t> buffer(4096);

  while (true) {
    const auto now = std::chrono::steady_clock::now();
    if (now - last_activity >= timeout) {
      (void)sc.send_message({}, SecureChannel::MsgType::PTY_EXIT);
      terminate_child(child_pid, SIGTERM);
      ::close(master_fd);
      wait_for_child(child_pid);
      return "PTY session timed out";
    }

    pollfd fds[2]{};
    fds[0].fd = master_fd;
    fds[0].events = POLLIN;
    fds[1].fd = sc_fd;
    fds[1].events = POLLIN;

    const int ready = ::poll(fds, 2, 100);
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      (void)sc.send_message({}, SecureChannel::MsgType::PTY_EXIT);
      ::close(master_fd);
      wait_for_child(child_pid);
      return "";
    }

    if (ready == 0) {
      continue;
    }

    if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
      const ssize_t n = ::read(master_fd, buffer.data(), buffer.size());
      if (n > 0) {
        last_activity = std::chrono::steady_clock::now();
        std::vector<uint8_t> output(buffer.begin(), buffer.begin() + n);
        audit_logger.log_event("system", "pty_output",
                               truncate_for_audit(output), "ok");
        if (!sc.send_message(output, SecureChannel::MsgType::PTY_OUTPUT)) {
          ::close(master_fd);
          wait_for_child(child_pid);
          return "";
        }
      } else {
        (void)sc.send_message({}, SecureChannel::MsgType::PTY_EXIT);
        ::close(master_fd);
        wait_for_child(child_pid);
        return "";
      }
    }

    if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
      std::vector<uint8_t> payload;
      SecureChannel::MsgType type = SecureChannel::MsgType::COMMAND;
      if (!sc.receive_message(payload, type)) {
        terminate_child(child_pid, SIGTERM);
        ::close(master_fd);
        wait_for_child(child_pid);
        return "";
      }

      last_activity = std::chrono::steady_clock::now();
      if (type == SecureChannel::MsgType::PTY_EXIT) {
        terminate_child(child_pid, SIGTERM);
        ::close(master_fd);
        wait_for_child(child_pid);
        return "";
      }
      if (type == SecureChannel::MsgType::PTY_INPUT &&
          !write_all(master_fd, payload)) {
        terminate_child(child_pid, SIGTERM);
        ::close(master_fd);
        wait_for_child(child_pid);
        return "failed to write PTY input";
      }
    }
  }
#endif
}

} // namespace tsh
