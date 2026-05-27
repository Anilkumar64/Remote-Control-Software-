#include "common/Parser.h"

#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using tsh::AstNode;
using tsh::OpType;
using tsh::Parser;

bool expect(bool condition, const std::string &message) {
  if (!condition) {
    std::cerr << "    " << message << '\n';
  }
  return condition;
}

bool args_equal(const std::vector<std::string> &actual,
                const std::vector<std::string> &expected) {
  return actual == expected;
}

bool expect_command(const std::shared_ptr<AstNode> &node,
                    const std::string &name,
                    const std::vector<std::string> &args) {
  return expect(node != nullptr, "node is null") &&
         expect(node->type == OpType::COMMAND, "node is not COMMAND") &&
         expect(node->name == name, "unexpected command name") &&
         expect(args_equal(node->args, args), "unexpected command args");
}

bool expect_throws(const std::string &command) {
  try {
    (void)Parser::parse_pipeline(command);
  } catch (const std::runtime_error &) {
    return true;
  } catch (...) {
    return expect(false, "threw non-runtime_error exception");
  }
  return expect(false, "did not throw");
}

bool run_case(const std::string &name, const std::function<bool()> &test) {
  bool passed = false;
  try {
    passed = test();
  } catch (const std::exception &ex) {
    std::cerr << "    unexpected exception: " << ex.what() << '\n';
    passed = false;
  } catch (...) {
    std::cerr << "    unexpected non-standard exception\n";
    passed = false;
  }

  std::cout << (passed ? "PASS " : "FAIL ") << name << '\n';
  return passed;
}

} // namespace

int main() {
  const std::vector<std::pair<std::string, std::function<bool()>>> tests = {
      {"ls", [] {
         return expect_command(Parser::parse_pipeline("ls"), "ls", {});
       }},
      {"ls -la", [] {
         return expect_command(Parser::parse_pipeline("ls -la"), "ls",
                               {"-la"});
       }},
      {"ls -la /tmp", [] {
         return expect_command(Parser::parse_pipeline("ls -la /tmp"), "ls",
                               {"-la", "/tmp"});
       }},
      {"ps aux | grep nginx", [] {
         const auto ast = Parser::parse_pipeline("ps aux | grep nginx");
         return expect(ast->type == OpType::PIPE, "root is not PIPE") &&
                expect_command(ast->left, "ps", {"aux"}) &&
                expect_command(ast->right, "grep", {"nginx"});
       }},
      {"cat file | grep x | sort", [] {
         const auto ast = Parser::parse_pipeline("cat file | grep x | sort");
         return expect(ast->type == OpType::PIPE, "root is not PIPE") &&
                expect(ast->left->type == OpType::PIPE, "left is not PIPE") &&
                expect_command(ast->left->left, "cat", {"file"}) &&
                expect_command(ast->left->right, "grep", {"x"}) &&
                expect_command(ast->right, "sort", {});
       }},
      {"echo hello > /tmp/out", [] {
         const auto ast = Parser::parse_pipeline("echo hello > /tmp/out");
         return expect(ast->type == OpType::REDIRECT_OUT,
                       "root is not REDIRECT_OUT") &&
                expect(ast->redirect_target == "/tmp/out",
                       "unexpected redirect target") &&
                expect_command(ast->left, "echo", {"hello"});
       }},
      {"echo hello >> /tmp/out", [] {
         const auto ast = Parser::parse_pipeline("echo hello >> /tmp/out");
         return expect(ast->type == OpType::REDIRECT_APPEND,
                       "root is not REDIRECT_APPEND") &&
                expect(ast->redirect_target == "/tmp/out",
                       "unexpected redirect target") &&
                expect_command(ast->left, "echo", {"hello"});
       }},
      {"cat < /tmp/in", [] {
         const auto ast = Parser::parse_pipeline("cat < /tmp/in");
         return expect(ast->type == OpType::REDIRECT_IN,
                       "root is not REDIRECT_IN") &&
                expect(ast->redirect_target == "/tmp/in",
                       "unexpected redirect target") &&
                expect_command(ast->left, "cat", {});
       }},
      {"sleep 10 &", [] {
         const auto ast = Parser::parse_pipeline("sleep 10 &");
         return expect(ast->type == OpType::BACKGROUND,
                       "root is not BACKGROUND") &&
                expect(ast->background, "background flag is false") &&
                expect_command(ast->left, "sleep", {"10"});
       }},
      {"empty string throws", [] { return expect_throws(""); }},
      {"whitespace throws", [] { return expect_throws("   "); }},
      {"dangling pipe throws", [] { return expect_throws("ps |"); }},
      {"leading pipe throws", [] { return expect_throws("| grep x"); }},
      {"rm -rf /", [] {
         return expect_command(Parser::parse_pipeline("rm -rf /"), "rm",
                               {"-rf", "/"});
       }},
      {"dd if=/dev/zero of=/dev/sda", [] {
         return expect_command(Parser::parse_pipeline(
                                   "dd if=/dev/zero of=/dev/sda"),
                               "dd", {"if=/dev/zero", "of=/dev/sda"});
       }},
      {"chmod 777 /etc/passwd", [] {
         return expect_command(Parser::parse_pipeline("chmod 777 /etc/passwd"),
                               "chmod", {"777", "/etc/passwd"});
       }},
      {"kill -9 1", [] {
         return expect_command(Parser::parse_pipeline("kill -9 1"), "kill",
                               {"-9", "1"});
       }},
      {"apt install nginx", [] {
         return expect_command(Parser::parse_pipeline("apt install nginx"),
                               "apt", {"install", "nginx"});
       }},
      {"systemctl restart nginx", [] {
         return expect_command(Parser::parse_pipeline("systemctl restart nginx"),
                               "systemctl", {"restart", "nginx"});
       }},
      {"cat /etc/passwd | grep root | cut -d: -f1", [] {
         const auto ast =
             Parser::parse_pipeline("cat /etc/passwd | grep root | cut -d: -f1");
         return expect(ast->type == OpType::PIPE, "root is not PIPE") &&
                expect(ast->left->type == OpType::PIPE, "left is not PIPE") &&
                expect_command(ast->left->left, "cat", {"/etc/passwd"}) &&
                expect_command(ast->left->right, "grep", {"root"}) &&
                expect_command(ast->right, "cut", {"-d:", "-f1"});
       }},
      {"echo quoted hello world", [] {
         return expect_command(Parser::parse_pipeline("echo \"hello world\""),
                               "echo", {"hello world"});
       }},
      {"ls -la | sort -r > /tmp/sorted.txt", [] {
         const auto ast =
             Parser::parse_pipeline("ls -la | sort -r > /tmp/sorted.txt");
         return expect(ast->type == OpType::PIPE, "root is not PIPE") &&
                expect_command(ast->left, "ls", {"-la"}) &&
                expect(ast->right->type == OpType::REDIRECT_OUT,
                       "right is not REDIRECT_OUT") &&
                expect(ast->right->redirect_target == "/tmp/sorted.txt",
                       "unexpected redirect target") &&
                expect_command(ast->right->left, "sort", {"-r"});
       }},
      {"find / -name quoted glob", [] {
         return expect_command(Parser::parse_pipeline("find / -name \"*.conf\""),
                               "find", {"/", "-name", "*.conf"});
       }},
      {"wc -l < /tmp/file", [] {
         const auto ast = Parser::parse_pipeline("wc -l < /tmp/file");
         return expect(ast->type == OpType::REDIRECT_IN,
                       "root is not REDIRECT_IN") &&
                expect(ast->redirect_target == "/tmp/file",
                       "unexpected redirect target") &&
                expect_command(ast->left, "wc", {"-l"});
       }},
      {"tail -f /var/log/syslog &", [] {
         const auto ast = Parser::parse_pipeline("tail -f /var/log/syslog &");
         return expect(ast->type == OpType::BACKGROUND,
                       "root is not BACKGROUND") &&
                expect(ast->background, "background flag is false") &&
                expect_command(ast->left, "tail", {"-f", "/var/log/syslog"});
       }},
  };

  int failures = 0;
  for (const auto &test : tests) {
    if (!run_case(test.first, test.second)) {
      ++failures;
    }
  }

  if (failures == 0) {
    std::cout << "ALL TESTS PASS (" << tests.size() << "/25)\n";
    return 0;
  }

  std::cout << "TESTS FAIL (" << failures << " failed, " << tests.size()
            << "/25 run)\n";
  return 1;
}
