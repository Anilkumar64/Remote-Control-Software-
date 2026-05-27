#include "common/ProcReader.h"

#include <cctype>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

std::vector<std::string> lines_of(const std::string &text) {
  std::vector<std::string> lines;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty()) {
      lines.push_back(line);
    }
  }
  return lines;
}

bool is_numeric(const std::string &text) {
  if (text.empty()) {
    return false;
  }
  for (unsigned char c : text) {
    if (std::isdigit(c) == 0) {
      return false;
    }
  }
  return true;
}

bool output_has_header(const std::string &output) {
  std::istringstream line(lines_of(output).empty() ? "" : lines_of(output)[0]);
  std::string pid;
  std::string name;
  std::string state;
  std::string rss;
  std::string cmdline;
  line >> pid >> name >> state >> rss >> cmdline;
  return pid == "PID" && name == "NAME" && state == "STATE" &&
         rss == "RSS_KB" && cmdline == "CMDLINE";
}

bool test_non_empty_on_linux() {
  return !tsh::ProcReader::read_all_processes().empty();
}

bool test_contains_header() {
  return output_has_header(tsh::ProcReader::read_all_processes());
}

bool test_contains_current_process() {
  const std::string output = tsh::ProcReader::read_all_processes();
  const std::string current_pid = std::to_string(static_cast<int>(getpid()));
  for (const auto &line : lines_of(output)) {
    std::istringstream parsed(line);
    std::string pid;
    parsed >> pid;
    if (pid == current_pid) {
      return true;
    }
  }
  return false;
}

bool test_contains_at_least_three_processes() {
  const auto lines = lines_of(tsh::ProcReader::read_all_processes());
  return lines.size() >= 4U;
}

bool test_each_process_line_has_numeric_pid() {
  const auto lines = lines_of(tsh::ProcReader::read_all_processes());
  if (lines.size() <= 1U) {
    return false;
  }

  for (std::size_t i = 1; i < lines.size(); ++i) {
    std::istringstream parsed(lines[i]);
    std::string pid;
    parsed >> pid;
    if (!is_numeric(pid)) {
      return false;
    }
  }
  return true;
}

bool test_no_crash_when_called_ten_times() {
  for (int i = 0; i < 10; ++i) {
    const std::string output = tsh::ProcReader::read_all_processes();
    if (output.empty()) {
      return false;
    }
  }
  return true;
}

bool run_test(const std::string &name, bool (*test)()) {
  const bool passed = test();
  std::cout << (passed ? "PASS" : "FAIL") << " " << name << '\n';
  return passed;
}

} // namespace

int main() {
  bool all_passed = true;
  all_passed &= run_test("non_empty_on_linux", test_non_empty_on_linux);
  all_passed &= run_test("contains_header", test_contains_header);
  all_passed &= run_test("contains_current_process", test_contains_current_process);
  all_passed &=
      run_test("contains_at_least_three_processes", test_contains_at_least_three_processes);
  all_passed &= run_test("each_process_line_has_numeric_pid",
                         test_each_process_line_has_numeric_pid);
  all_passed &= run_test("no_crash_when_called_ten_times",
                         test_no_crash_when_called_ten_times);

  return all_passed ? 0 : 1;
}
