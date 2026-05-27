#include "server/PipelineValidator.h"

#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using tsh::AstNode;
using tsh::OpType;
using tsh::PipelineValidator;

std::shared_ptr<AstNode> command(const std::string &name,
                                 std::vector<std::string> args = {}) {
  return std::make_shared<AstNode>(OpType::COMMAND, name, std::move(args));
}

std::shared_ptr<AstNode> pipe_node(std::shared_ptr<AstNode> left,
                                   std::shared_ptr<AstNode> right) {
  auto node = std::make_shared<AstNode>(OpType::PIPE);
  node->left = std::move(left);
  node->right = std::move(right);
  return node;
}

std::shared_ptr<AstNode> redirect_node(OpType type,
                                       std::shared_ptr<AstNode> left,
                                       const std::string &target) {
  auto node = std::make_shared<AstNode>(type);
  node->left = std::move(left);
  node->redirect_target = target;
  return node;
}

bool expect_pass(const std::shared_ptr<AstNode> &ast) {
  try {
    PipelineValidator validator;
    validator.validate(ast);
    return true;
  } catch (const std::exception &ex) {
    std::cerr << "    unexpected exception: " << ex.what() << '\n';
    return false;
  }
}

bool expect_throw(const std::shared_ptr<AstNode> &ast,
                  const std::string &message_fragment) {
  try {
    PipelineValidator validator;
    validator.validate(ast);
  } catch (const std::runtime_error &ex) {
    const std::string message = ex.what();
    if (message.empty()) {
      std::cerr << "    exception message is empty\n";
      return false;
    }
    if (message.find(message_fragment) == std::string::npos) {
      std::cerr << "    message did not contain '" << message_fragment
                << "': " << message << '\n';
      return false;
    }
    return true;
  } catch (const std::exception &ex) {
    std::cerr << "    threw non-runtime_error exception: " << ex.what()
              << '\n';
    return false;
  }

  std::cerr << "    did not throw\n";
  return false;
}

bool run_case(const std::string &name, const std::function<bool()> &test) {
  bool passed = false;
  try {
    passed = test();
  } catch (const std::exception &ex) {
    std::cerr << "    unexpected exception outside assertion: " << ex.what()
              << '\n';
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
      {"Valid: ls -la", [] { return expect_pass(command("ls", {"-la"})); }},
      {"Valid: ps aux | grep nginx",
       [] {
         return expect_pass(
             pipe_node(command("ps", {"aux"}), command("grep", {"nginx"})));
       }},
      {"Valid: echo hello > /tmp/out",
       [] {
         return expect_pass(
             redirect_node(OpType::REDIRECT_OUT, command("echo", {"hello"}),
                           "/tmp/out"));
       }},
      {"Invalid: nullptr AST",
       [] { return expect_throw(nullptr, "AST is null"); }},
      {"Invalid: COMMAND with name /bin/bash",
       [] { return expect_throw(command("/bin/bash"), "path traversal"); }},
      {"Invalid: COMMAND with name ../bin/sh",
       [] { return expect_throw(command("../bin/sh"), "path traversal"); }},
      {"Invalid: COMMAND with empty name",
       [] { return expect_throw(command(" \t "), "empty name"); }},
      {"Invalid: COMMAND with name containing null byte",
       [] {
         return expect_throw(command(std::string("bad\0cmd", 7)),
                             "null byte");
       }},
      {"Invalid: PIPE with nullptr left",
       [] { return expect_throw(pipe_node(nullptr, command("grep")), "left"); }},
      {"Invalid: REDIRECT_OUT with empty target",
       [] {
         return expect_throw(redirect_node(OpType::REDIRECT_OUT,
                                           command("echo", {"hello"}), ""),
                             "empty target");
       }},
      {"Invalid: argument of 4097 characters",
       [] {
         return expect_throw(command("echo", {std::string(4097, 'a')}),
                             "4096");
       }},
      {"Invalid: command name of 257 characters",
       [] { return expect_throw(command(std::string(257, 'a')), "256"); }},
      {"Valid: exactly 256 total arguments",
       [] {
         std::vector<std::string> args(256, "x");
         return expect_pass(command("echo", std::move(args)));
       }},
      {"Invalid: 257 total arguments",
       [] {
         std::vector<std::string> args(257, "x");
         return expect_throw(command("echo", std::move(args)), "256");
       }},
  };

  int failures = 0;
  for (const auto &test : tests) {
    if (!run_case(test.first, test.second)) {
      ++failures;
    }
  }

  if (failures == 0) {
    std::cout << "ALL TESTS PASS (" << tests.size() << '/' << tests.size()
              << ")\n";
    return 0;
  }

  std::cout << "TESTS FAIL (" << failures << " failed, " << tests.size()
            << " run)\n";
  return 1;
}
