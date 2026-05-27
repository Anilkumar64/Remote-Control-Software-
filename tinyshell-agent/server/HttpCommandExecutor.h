#pragma once

#include "../config/tsh_config.h"
#include "ExecutionSandbox.h"
#include "RiskScorer.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace tsh {

struct ShellResult {
  std::string output;
  int exit_code = -1;
  bool timed_out = false;
  bool output_truncated = false;
};

class HttpCommandExecutor {
public:
  static ShellResult execute_allowed_command(const std::string &command) {
    ShellResult result;
    if (command.empty()) {
      result.output = "empty command\n";
      result.exit_code = 2;
      return result;
    }
    if (command.size() > 8192) {
      result.output = "command is too long\n";
      result.exit_code = 2;
      return result;
    }
    const double risk = RiskScorer::score(command);
    if (risk >= RiskScorer::BLOCK_THRESHOLD) {
      result.output = "command blocked by risk scorer: " +
                      std::to_string(static_cast<int>(risk)) + "\n";
      result.exit_code = 126;
      return result;
    }

    std::vector<std::string> argv_strings;
    if (!parse_command_argv(command, &argv_strings) ||
        !allowed_command_argv(argv_strings)) {
      result.output = "command blocked by allowlist\n";
      result.exit_code = 126;
      return result;
    }
    const std::string executable = allowed_executable_path(argv_strings[0]);
    if (executable.empty()) {
      result.output = "allowed executable not found\n";
      result.exit_code = 127;
      return result;
    }

    int pipefd[2] = {-1, -1};
    if (pipe(pipefd) != 0) {
      result.output = "pipe() failed\n";
      return result;
    }

    const pid_t pid = fork();
    if (pid < 0) {
      close(pipefd[0]);
      close(pipefd[1]);
      result.output = "fork() failed\n";
      return result;
    }

    if (pid == 0) {
      close(pipefd[0]);
      dup2(pipefd[1], STDOUT_FILENO);
      dup2(pipefd[1], STDERR_FILENO);
      close(pipefd[1]);
      tsh::ExecutionSandbox::apply_http_child();
      std::vector<char *> argv;
      argv.reserve(argv_strings.size() + 1);
      argv.push_back(const_cast<char *>(executable.c_str()));
      for (std::size_t i = 1; i < argv_strings.size(); ++i)
        argv.push_back(const_cast<char *>(argv_strings[i].c_str()));
      argv.push_back(nullptr);
      execv(executable.c_str(), argv.data());
      _exit(127);
    }

    close(pipefd[1]);
    const int flags = fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0)
      fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

    const auto deadline =
        std::chrono::steady_clock::now() +
        std::chrono::milliseconds(configured_exec_timeout_ms());
    const std::size_t output_limit = configured_exec_output_limit();
    bool child_done = false;
    int child_status = 0;

    while (true) {
      char buf[4096];
      const ssize_t n = read(pipefd[0], buf, sizeof(buf));
      if (n > 0) {
        const std::size_t remaining = result.output.size() < output_limit
                                          ? output_limit - result.output.size()
                                          : 0;
        if (remaining > 0) {
          result.output.append(buf, static_cast<std::size_t>(std::min<ssize_t>(
                                        n, static_cast<ssize_t>(remaining))));
        }
        if (static_cast<std::size_t>(n) > remaining)
          result.output_truncated = true;
      }

      if (!child_done) {
        const pid_t waited = waitpid(pid, &child_status, WNOHANG);
        if (waited == pid)
          child_done = true;
      }

      if (child_done && n <= 0)
        break;

      if (std::chrono::steady_clock::now() >= deadline) {
        result.timed_out = true;
        terminate_process_tree(pid, SIGTERM);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        terminate_process_tree(pid, SIGKILL);
        waitpid(pid, &child_status, 0);
        child_done = true;
      }

      if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    close(pipefd[0]);

    if (!child_done)
      waitpid(pid, &child_status, 0);
    if (WIFEXITED(child_status))
      result.exit_code = WEXITSTATUS(child_status);
    else if (WIFSIGNALED(child_status))
      result.exit_code = 128 + WTERMSIG(child_status);

    if (result.output.empty())
      result.output = "(no output)\n";
    if (result.output_truncated)
      result.output += "\n[output truncated]\n";
    if (result.timed_out)
      result.output += "\n[command timed out]\n";
    return result;
  }

private:
  static bool parse_command_argv(const std::string &command,
                                 std::vector<std::string> *argv) {
    argv->clear();
    std::string current;
    char quote = '\0';
    bool escaped = false;
    for (char c : command) {
      if (escaped) {
        current += c;
        escaped = false;
        continue;
      }
      if (c == '\\') {
        escaped = true;
        continue;
      }
      if (quote != '\0') {
        if (c == quote)
          quote = '\0';
        else
          current += c;
        continue;
      }
      if (c == '\'' || c == '"') {
        quote = c;
        continue;
      }
      if (std::isspace(static_cast<unsigned char>(c))) {
        if (!current.empty()) {
          argv->push_back(current);
          current.clear();
        }
        continue;
      }
      current += c;
    }
    if (escaped || quote != '\0')
      return false;
    if (!current.empty())
      argv->push_back(current);
    return !argv->empty();
  }

  static std::string command_name_from_root(const std::string &root) {
    const auto slash = root.rfind('/');
    return (slash != std::string::npos) ? root.substr(slash + 1) : root;
  }

  static bool allowed_command_argv(const std::vector<std::string> &argv) {
    if (argv.empty())
      return false;
    const std::string name = command_name_from_root(argv[0]);
    std::vector<std::string> args(argv.begin() + 1, argv.end());
    if (name == "uptime" || name == "who" || name == "whoami") {
      return args.empty();
    }
    if (name == "uname") {
      return args.empty() || (args.size() == 1 && args[0] == "-a");
    }
    if (name == "free") {
      return args.empty() || (args.size() == 1 && args[0] == "-m");
    }
    if (name == "netstat") {
      return args.empty() || (args.size() == 1 && args[0] == "-tulpn");
    }
    if (name == "df") {
      if (args.size() > 1)
        return false;
      if (args.empty())
        return true;
      return args[0] == "-h" || args[0] == "--human-readable";
    }
    if (name == "ps") {
      if (args.size() > 2)
        return false;
      for (const auto &arg : args) {
        if (arg != "-ef" && arg != "aux")
          return false;
      }
      return true;
    }
    if (name == "ls") {
      if (args.size() > 2)
        return false;
      bool saw_path = false;
      for (const auto &arg : args) {
        if (arg == "-l" || arg == "-a" || arg == "-la" || arg == "-al")
          continue;
        if (saw_path || arg.empty() || arg[0] == '-')
          return false;
        saw_path = true;
      }
      return true;
    }
    return false;
  }

  static std::string allowed_executable_path(const std::string &root) {
    const std::string name = command_name_from_root(root);
    const std::vector<std::string> candidates = {
        "/usr/bin/" + name, "/bin/" + name, "/usr/sbin/" + name,
        "/sbin/" + name};
    for (const auto &candidate : candidates) {
      if (access(candidate.c_str(), X_OK) == 0)
        return candidate;
    }
    return {};
  }

  static bool proc_ppid(pid_t pid, pid_t *ppid) {
    std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    if (!std::getline(stat, line))
      return false;
    const auto rparen = line.rfind(')');
    if (rparen == std::string::npos || rparen + 4 >= line.size())
      return false;
    std::istringstream fields(line.substr(rparen + 2));
    char state = '\0';
    long parent = -1;
    fields >> state >> parent;
    if (!fields || parent < 0)
      return false;
    *ppid = static_cast<pid_t>(parent);
    return true;
  }

  static std::vector<pid_t> child_pids_of(pid_t parent) {
    std::vector<pid_t> children;
#if defined(__linux__)
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator("/proc", ec)) {
      if (ec)
        break;
      const std::string name = entry.path().filename().string();
      if (name.empty() ||
          !std::all_of(name.begin(), name.end(),
                       [](unsigned char c) { return std::isdigit(c); }))
        continue;
      pid_t pid = 0;
      try {
        pid = static_cast<pid_t>(std::stol(name));
      } catch (...) {
        continue;
      }
      pid_t ppid = -1;
      if (proc_ppid(pid, &ppid) && ppid == parent)
        children.push_back(pid);
    }
#else
    (void)parent;
#endif
    return children;
  }

  static void collect_descendants(pid_t parent, std::vector<pid_t> *out) {
    for (pid_t child : child_pids_of(parent)) {
      collect_descendants(child, out);
      out->push_back(child);
    }
  }

  static void terminate_process_tree(pid_t root, int signal_number) {
    std::vector<pid_t> descendants;
    collect_descendants(root, &descendants);
    for (pid_t pid : descendants)
      kill(pid, signal_number);
    kill(root, signal_number);
  }

  static int configured_exec_timeout_ms() {
    if (const char *raw = std::getenv("TSH_HTTP_EXEC_TIMEOUT_MS")) {
      try {
        return std::clamp(std::stoi(raw), 1000, 300000);
      } catch (...) {
      }
    }
    return 30000;
  }

  static std::size_t configured_exec_output_limit() {
    if (const char *raw = std::getenv("TSH_HTTP_EXEC_OUTPUT_MAX")) {
      try {
        return std::clamp<std::size_t>(std::stoull(raw), 4096,
                                       16ULL * 1024ULL * 1024ULL);
      } catch (...) {
      }
    }
    return 1024ULL * 1024ULL;
  }
};

} // namespace tsh
