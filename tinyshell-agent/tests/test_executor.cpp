#include "common/ProcReader.h"
#include "server/Pipeline.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

using tsh::AstNode;
using tsh::Executor;
using tsh::OpType;

bool expect(bool condition, const std::string &message) {
  if (!condition) {
    std::cerr << "    " << message << '\n';
  }
  return condition;
}

std::shared_ptr<AstNode> command(const std::string &name,
                                 std::vector<std::string> args = {}) {
  return std::make_shared<AstNode>(OpType::COMMAND, name, std::move(args));
}

std::filesystem::path temp_path(const std::string &suffix) {
  return std::filesystem::temp_directory_path() /
         ("tsh-executor-test-" + std::to_string(static_cast<long long>(getpid())) +
          "-" + suffix);
}

std::string read_file(const std::filesystem::path &path) {
  std::ifstream in(path);
  return std::string(std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>());
}

bool test_null_returns_empty() { return Executor::execute(nullptr).empty(); }

bool test_ps_uses_proc_reader() {
  const std::string output = Executor::execute(command("ps"));
  return expect(!output.empty(), "ps output is empty") &&
         expect(output.find("PID") != std::string::npos,
                "ps output does not contain process header");
}

bool test_echo_hello() {
  return expect(Executor::execute(command("echo", {"hello"})) == "hello\n",
                "echo output mismatch");
}

bool test_ls_tmp() {
  return expect(!Executor::execute(command("ls", {"/tmp"})).empty(),
                "ls /tmp output is empty");
}

bool test_nonexistent_command() {
  const std::string output =
      Executor::execute(command("nonexistent_command_xyz"));
  return expect(output.find("Failed to execute") != std::string::npos ||
                    output.find("not found") != std::string::npos,
                "missing failure text");
}

bool test_pipe_echo_grep() {
  auto pipe = std::make_shared<AstNode>(OpType::PIPE);
  pipe->left = command("echo", {"hello"});
  pipe->right = command("grep", {"hello"});
  return expect(Executor::execute(pipe) == "hello\n", "pipe output mismatch");
}

bool test_redirect_out() {
  const auto path = temp_path("redirect-out.txt");
  std::filesystem::remove(path);

  auto redirect = std::make_shared<AstNode>(OpType::REDIRECT_OUT);
  redirect->left = command("echo", {"hello"});
  redirect->redirect_target = path.string();

  const std::string output = Executor::execute(redirect);
  const bool ok = expect(output.empty(), "redirect returned output") &&
                  expect(read_file(path) == "hello\n",
                         "redirect file contents mismatch");
  std::filesystem::remove(path);
  return ok;
}

bool test_background_returns_quickly() {
  auto bg = std::make_shared<AstNode>(OpType::BACKGROUND);
  bg->left = command("sleep", {"1"});

  const auto start = std::chrono::steady_clock::now();
  const std::string output = Executor::execute(bg);
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - start);

  return expect(output == "Started in background\n",
                "background output mismatch") &&
         expect(elapsed < std::chrono::milliseconds(500),
                "background execution waited too long");
}

bool run_test(const std::string &name, const std::function<bool()> &test) {
  bool passed = false;
  try {
    passed = test();
  } catch (const std::exception &ex) {
    std::cerr << "    unexpected exception: " << ex.what() << '\n';
  } catch (...) {
    std::cerr << "    unexpected non-standard exception\n";
  }

  std::cout << (passed ? "PASS " : "FAIL ") << name << '\n';
  return passed;
}

} // namespace

int main() {
  const std::vector<std::pair<std::string, std::function<bool()>>> tests = {
      {"null_returns_empty", test_null_returns_empty},
      {"ps_uses_proc_reader", test_ps_uses_proc_reader},
      {"echo_hello", test_echo_hello},
      {"ls_tmp", test_ls_tmp},
      {"nonexistent_command", test_nonexistent_command},
      {"pipe_echo_grep", test_pipe_echo_grep},
      {"redirect_out", test_redirect_out},
      {"background_returns_quickly", test_background_returns_quickly},
  };

  int failures = 0;
  for (const auto &test : tests) {
    if (!run_test(test.first, test.second)) {
      ++failures;
    }
  }

  if (failures == 0) {
    std::cout << "ALL TESTS PASS\n";
    return 0;
  }

  std::cout << "TESTS FAIL (" << failures << " failed)\n";
  return 1;
}
