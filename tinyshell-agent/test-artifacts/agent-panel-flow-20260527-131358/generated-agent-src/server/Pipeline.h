#pragma once
#include "../common/Ast.h"
#include "../common/ProcReader.h"
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace tsh {

// Helper to evaluate basic filter expressions like "cpu > 80"
// inline: defined in a header included by multiple TUs; without inline the
// linker sees a duplicate symbol from every .cpp that includes Pipeline.h.
inline bool eval_filter(const ProcessRecord &p, const std::string &expr) {
  std::istringstream in(expr);
  std::string field;
  std::string op;
  std::string value;
  in >> field >> op;
  std::getline(in, value);
  const auto first = value.find_first_not_of(" \t\r\n\"'");
  const auto last = value.find_last_not_of(" \t\r\n\"'");
  if (first == std::string::npos || last == std::string::npos)
    return false;
  value = value.substr(first, last - first + 1);

  auto compare_number = [&](double actual) {
    try {
      const double expected = std::stod(value);
      if (op == ">")
        return actual > expected;
      if (op == ">=")
        return actual >= expected;
      if (op == "<")
        return actual < expected;
      if (op == "<=")
        return actual <= expected;
      if (op == "==" || op == "=")
        return actual == expected;
      if (op == "!=")
        return actual != expected;
    } catch (...) {
    }
    return false;
  };

  auto compare_string = [&](const std::string &actual) {
    if (op == "==" || op == "=")
      return actual == value;
    if (op == "!=")
      return actual != value;
    if (op == "~" || op == "contains")
      return actual.find(value) != std::string::npos;
    return false;
  };

  if (field == "cpu")
    return compare_number(p.cpu_usage);
  if (field == "pid")
    return compare_number(p.pid);
  if (field == "ppid")
    return compare_number(p.ppid);
  if (field == "mem" || field == "mem_kb")
    return compare_number(static_cast<double>(p.mem_kb));
  if (field == "name")
    return compare_string(p.name);
  if (field == "state")
    return compare_string(p.state);

  return false;
}

// Concept for valid pipeline data
template <typename T,
          typename = std::enable_if_t<std::is_copy_constructible_v<T> &&
                                      std::is_move_constructible_v<T>>>

class TypedStream {
  std::vector<T> data;

public:
  explicit TypedStream(std::vector<T> d) : data(std::move(d)) {}

  TypedStream<T> filter(std::function<bool(const T &)> predicate) {
    std::vector<T> result;
    for (const auto &item : data)
      if (predicate(item))
        result.push_back(item);
    return TypedStream<T>(std::move(result));
  }

  const std::vector<T> &collect() const { return data; }
};

struct ExecutionResult {
  std::string output;
  pid_t child_pid = -1;

  bool empty() const { return output.empty(); }
  operator std::string() const { return output; }
};

inline bool operator==(const ExecutionResult &lhs, const std::string &rhs) {
  return lhs.output == rhs;
}

inline bool operator==(const std::string &lhs, const ExecutionResult &rhs) {
  return lhs == rhs.output;
}

// The Execution Engine that traverses the AST
class Executor {
public:
  static ExecutionResult
  execute(std::shared_ptr<AstNode> ast,
          std::shared_ptr<std::atomic<pid_t>> child_pid = {}) {
    if (!ast) {
      return {};
    }

    switch (ast->type) {
    case OpType::COMMAND:
      if (ast->name == "ps") {
        return {clamp_output(ProcReader::read_all_processes()), -1};
      }
      return execute_simple_command(ast->name, ast->args, child_pid);
    case OpType::PIPE:
      return execute_pipe(ast);
    case OpType::REDIRECT_OUT:
      write_file(ast->redirect_target, execute(ast->left).output, false);
      return {};
    case OpType::REDIRECT_APPEND:
      write_file(ast->redirect_target, execute(ast->left).output, true);
      return {};
    case OpType::REDIRECT_IN:
      return execute_with_stdin(ast->left, ast->redirect_target, child_pid);
    case OpType::BACKGROUND:
      return execute_background(ast->left);
    }

    return {};
  }

private:
  static constexpr std::size_t kMaxOutput = 1024ULL * 1024ULL;

  static std::string clamp_output(std::string output) {
    if (output.size() > kMaxOutput) {
      output.resize(kMaxOutput);
      output += "\n[output truncated]\n";
    }
    return output;
  }

  static std::string shell_quote(const std::string &value) {
    std::string quoted = "'";
    for (char c : value) {
      if (c == '\'') {
        quoted += "'\\''";
      } else {
        quoted += c;
      }
    }
    quoted += "'";
    return quoted;
  }

  static std::string command_string(const std::string &name,
                                    const std::vector<std::string> &args) {
    std::string command = name;
    for (const auto &arg : args) {
      command += ' ';
      command += arg;
    }
    return command;
  }

  static ExecutionResult
  read_from_exec(const std::string &name, const std::vector<std::string> &args,
                 const std::string &input_path,
                 std::shared_ptr<std::atomic<pid_t>> child_pid) {
    int pipe_fds[2] = {-1, -1};
    if (pipe(pipe_fds) != 0)
      return {"Failed to execute: " + name + "\n", -1};

    const pid_t pid = fork();
    if (pid < 0) {
      close(pipe_fds[0]);
      close(pipe_fds[1]);
      return {"Failed to execute: " + name + "\n", -1};
    }

    if (pid == 0) {
      close(pipe_fds[0]);
      if (!input_path.empty()) {
        const int in_fd = open(input_path.c_str(), O_RDONLY);
        if (in_fd < 0)
          _exit(127);
        dup2(in_fd, STDIN_FILENO);
        close(in_fd);
      }
      dup2(pipe_fds[1], STDOUT_FILENO);
      dup2(pipe_fds[1], STDERR_FILENO);
      close(pipe_fds[1]);
      std::vector<std::string> storage;
      storage.reserve(args.size() + 1U);
      storage.push_back(name);
      storage.insert(storage.end(), args.begin(), args.end());
      std::vector<char *> argv;
      argv.reserve(storage.size() + 1U);
      for (auto &part : storage)
        argv.push_back(part.data());
      argv.push_back(nullptr);
      execvp(argv[0], argv.data());
      _exit(127);
    }

    close(pipe_fds[1]);
    if (child_pid)
      child_pid->store(pid, std::memory_order_release);

    std::string output;
    bool truncated = false;
    std::array<char, 4096> buf{};
    while (output.size() < kMaxOutput) {
      const ssize_t n = read(pipe_fds[0], buf.data(), buf.size());
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0) {
        break;
      }
      const std::size_t remaining = kMaxOutput - output.size();
      if (static_cast<std::size_t>(n) > remaining) {
        output.append(buf.data(), remaining);
        truncated = true;
        break;
      }
      output.append(buf.data(), static_cast<std::size_t>(n));
    }
    close(pipe_fds[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (output.empty() && status != 0) {
      return {"Failed to execute: " + command_string(name, args) + "\n", pid};
    }
    if (truncated || output.size() > kMaxOutput) {
      output.resize(kMaxOutput);
      output += "\n[output truncated]\n";
    }
    return {output, pid};
  }

  static ExecutionResult
  execute_simple_command(const std::string &name,
                         const std::vector<std::string> &args,
                         std::shared_ptr<std::atomic<pid_t>> child_pid) {
    return read_from_exec(name, args, "", std::move(child_pid));
  }

  static ExecutionResult execute_command_with_stdin(
      const std::string &name, const std::vector<std::string> &args,
      const std::string &input_path,
      std::shared_ptr<std::atomic<pid_t>> child_pid) {
    return read_from_exec(name, args, input_path, std::move(child_pid));
  }

  static std::string make_temp_path() {
    std::string pattern = "/tmp/tsh-pipeline-XXXXXX";
    std::vector<char> writable(pattern.begin(), pattern.end());
    writable.push_back('\0');
    const int fd = mkstemp(writable.data());
    if (fd < 0) {
      return "";
    }
    close(fd);
    return std::string(writable.data());
  }

  static bool write_file(const std::string &path, const std::string &content,
                         bool append) {
    std::ofstream out(path, append ? std::ios::app : std::ios::trunc);
    if (!out) {
      return false;
    }
    out << content;
    return static_cast<bool>(out);
  }

  static ExecutionResult
  execute_with_stdin(const std::shared_ptr<AstNode> &ast,
                     const std::string &input_path,
                     std::shared_ptr<std::atomic<pid_t>> child_pid = {}) {
    if (!ast) {
      return {};
    }
    if (ast->type == OpType::COMMAND) {
      if (ast->name == "ps") {
        return {clamp_output(ProcReader::read_all_processes()), -1};
      }
      return execute_command_with_stdin(ast->name, ast->args, input_path,
                                        std::move(child_pid));
    }
    if (ast->type == OpType::REDIRECT_OUT ||
        ast->type == OpType::REDIRECT_APPEND) {
      const std::string output =
          execute_with_stdin(ast->left, input_path).output;
      write_file(ast->redirect_target, output,
                 ast->type == OpType::REDIRECT_APPEND);
      return {};
    }
    return execute(ast);
  }

  static ExecutionResult execute_pipe(const std::shared_ptr<AstNode> &ast) {
    const std::string left_output = execute(ast->left).output;
    const std::string temp_path = make_temp_path();
    if (temp_path.empty()) {
      return {"Failed to execute pipe: could not create temp file\n", -1};
    }

    write_file(temp_path, left_output, false);
    ExecutionResult right_output = execute_with_stdin(ast->right, temp_path);
    std::filesystem::remove(temp_path);
    right_output.output = clamp_output(right_output.output);
    return right_output;
  }

  static ExecutionResult execute_background(const std::shared_ptr<AstNode> &ast) {
    const pid_t pid = fork();
    if (pid < 0) {
      return {"Failed to start in background\n", -1};
    }
    if (pid == 0) {
      (void)execute(ast);
      _exit(0);
    }
    return {"Started in background\n", pid};
  }
};
} // namespace tsh
