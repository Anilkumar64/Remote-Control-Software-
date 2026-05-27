#include "common/Parser.h"
#include "server/ExecutionGuard.h"
#include "server/Pipeline.h"
#include "server/PipelineValidator.h"
#include "server/RiskScorer.h"

#include <chrono>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

bool expect(bool condition, const std::string &message) {
  if (!condition) {
    std::cerr << "    " << message << '\n';
  }
  return condition;
}

bool validate_score_execute(const std::string &input, int expected_score,
                            std::chrono::milliseconds timeout,
                            std::string *output) {
  const auto ast = tsh::Parser::parse_pipeline(input);
  tsh::PipelineValidator validator;
  validator.validate(ast);
  const int score = tsh::RiskScorer::calculate_score(ast);
  if (!expect(score == expected_score, "risk score mismatch")) {
    return false;
  }
  *output = tsh::ExecutionGuard::execute_with_timeout(
      timeout, [ast] { return tsh::Executor::execute(ast); });
  return true;
}

bool test_safe_command_executes() {
  std::string output;
  return validate_score_execute("echo hello world", 0,
                                std::chrono::milliseconds(5000), &output) &&
         expect(output.find("hello world") != std::string::npos,
                "echo output missing");
}

bool test_dangerous_command_blocked_by_risk() {
  const auto ast = tsh::Parser::parse_pipeline("rm -rf /");
  tsh::PipelineValidator().validate(ast);
  const int score = tsh::RiskScorer::calculate_score(ast);
  return expect(score >= 70, "rm -rf / score below block threshold");
}

bool test_ps_routes_to_proc_reader() {
  std::string output;
  return validate_score_execute("ps", 0, std::chrono::milliseconds(5000),
                                &output) &&
         expect(output.find("PID") != std::string::npos &&
                    output.find("NAME") != std::string::npos &&
                    output.find("STATE") != std::string::npos &&
                    output.find("RSS_KB") != std::string::npos &&
                    output.find("CMDLINE") != std::string::npos,
                "ps header missing");
}

bool test_unknown_command_error() {
  std::string output;
  return validate_score_execute("nonexistent_xyz_command_abc", 5,
                                std::chrono::milliseconds(5000), &output) &&
         expect(output.find("Failed to execute") != std::string::npos ||
                    output.find("not found") != std::string::npos,
                "unknown command did not return error text");
}

bool test_pipe_command_works() {
  std::string output;
  return validate_score_execute("echo hello | grep hello", 0,
                                std::chrono::milliseconds(5000), &output) &&
         expect(output.find("hello") != std::string::npos,
                "pipe output missing");
}

bool test_timeout_enforced() {
  const auto ast = tsh::Parser::parse_pipeline("sleep 10");
  tsh::PipelineValidator().validate(ast);
  const int score = tsh::RiskScorer::calculate_score(ast);
  const std::string output = tsh::ExecutionGuard::execute_with_timeout(
      std::chrono::milliseconds(100), [ast] { return tsh::Executor::execute(ast); });
  return expect(score == 5, "sleep score mismatch") &&
         expect(output.find("timed out") != std::string::npos,
                "timeout message missing");
}

bool test_path_traversal_blocked() {
  const auto ast = tsh::Parser::parse_pipeline("/bin/bash -c 'echo pwned'");
  try {
    tsh::PipelineValidator().validate(ast);
  } catch (const std::runtime_error &ex) {
    return expect(std::string(ex.what()).find("path traversal") !=
                      std::string::npos,
                  "wrong validator error");
  }
  std::cerr << "    validator did not throw\n";
  return false;
}

bool test_risk_threshold_gate() {
  const auto ast =
      tsh::Parser::parse_pipeline("dd if=/dev/zero of=/dev/null");
  const int score = tsh::RiskScorer::calculate_score(ast);
  return expect(score == 80, "dd score mismatch") &&
         expect(score >= 70, "threshold gate did not block");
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
  int failures = 0;
  failures += !run_test("safe_command_executes", test_safe_command_executes);
  failures += !run_test("dangerous_command_blocked_by_risk",
                        test_dangerous_command_blocked_by_risk);
  failures += !run_test("ps_routes_to_proc_reader", test_ps_routes_to_proc_reader);
  failures += !run_test("unknown_command_returns_error", test_unknown_command_error);
  failures += !run_test("pipe_command_works", test_pipe_command_works);
  failures += !run_test("timeout_is_enforced", test_timeout_enforced);
  failures += !run_test("path_traversal_blocked", test_path_traversal_blocked);
  failures += !run_test("risk_threshold_gate", test_risk_threshold_gate);

  if (failures == 0) {
    std::cout << "ALL TESTS PASS\n";
    return 0;
  }
  std::cout << "TESTS FAIL\n";
  return 1;
}
