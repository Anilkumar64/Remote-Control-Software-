#include "server/StructuredAuditLogger.h"

#include <atomic>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

std::filesystem::path unique_temp_dir(const std::string &name) {
  const auto suffix =
      std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         (name + "_" + std::to_string(suffix));
}

bool is_hex(char c) {
  return std::isxdigit(static_cast<unsigned char>(c)) != 0;
}

bool parse_json_string(const std::string &line, std::size_t *pos,
                       std::string *out) {
  if (*pos >= line.size() || line[*pos] != '"') {
    return false;
  }
  ++(*pos);
  out->clear();
  while (*pos < line.size()) {
    const char c = line[*pos];
    ++(*pos);
    if (c == '"') {
      return true;
    }
    if (static_cast<unsigned char>(c) < 0x20) {
      return false;
    }
    if (c != '\\') {
      out->push_back(c);
      continue;
    }
    if (*pos >= line.size()) {
      return false;
    }
    const char escaped = line[*pos];
    ++(*pos);
    switch (escaped) {
    case '"':
    case '\\':
    case '/':
    case 'b':
    case 'f':
    case 'n':
    case 'r':
    case 't':
      out->push_back(escaped);
      break;
    case 'u':
      if (*pos + 4 > line.size() || !is_hex(line[*pos]) ||
          !is_hex(line[*pos + 1]) || !is_hex(line[*pos + 2]) ||
          !is_hex(line[*pos + 3])) {
        return false;
      }
      *pos += 4;
      out->push_back('?');
      break;
    default:
      return false;
    }
  }
  return false;
}

bool parse_json_object(const std::string &line,
                       std::map<std::string, std::string> *fields) {
  fields->clear();
  std::size_t pos = 0;
  if (line.empty() || line[pos] != '{') {
    return false;
  }
  ++pos;

  while (pos < line.size()) {
    if (line[pos] == '}') {
      ++pos;
      return pos == line.size();
    }

    std::string key;
    std::string value;
    if (!parse_json_string(line, &pos, &key)) {
      return false;
    }
    if (pos >= line.size() || line[pos] != ':') {
      return false;
    }
    ++pos;
    if (!parse_json_string(line, &pos, &value)) {
      return false;
    }
    (*fields)[key] = value;

    if (pos >= line.size()) {
      return false;
    }
    if (line[pos] == ',') {
      ++pos;
      continue;
    }
    if (line[pos] == '}') {
      ++pos;
      return pos == line.size();
    }
    return false;
  }
  return false;
}

bool has_required_fields(const std::map<std::string, std::string> &fields) {
  return fields.count("ts") == 1 && fields.count("user") == 1 &&
         fields.count("action") == 1 && fields.count("resource") == 1 &&
         fields.count("result") == 1;
}

bool valid_audit_line(const std::string &line) {
  std::map<std::string, std::string> fields;
  return parse_json_object(line, &fields) && has_required_fields(fields);
}

std::vector<std::string> read_all_lines(const std::filesystem::path &path) {
  std::ifstream in(path);
  std::vector<std::string> lines;
  std::string line;
  while (std::getline(in, line)) {
    lines.push_back(line);
  }
  return lines;
}

bool test_log_event_writes_line_to_file() {
  const auto dir = unique_temp_dir("tsh_audit_write");
  std::filesystem::create_directories(dir);
  const auto path = dir / "audit.log";

  tsh::StructuredAuditLogger logger(path.string());
  logger.log_event("controller-abc", "exec", "ls -la", "ok");

  const auto lines = read_all_lines(path);
  std::filesystem::remove_all(dir);
  return lines.size() == 1;
}

bool test_written_line_is_valid_json_with_fields() {
  const auto dir = unique_temp_dir("tsh_audit_json");
  std::filesystem::create_directories(dir);
  const auto path = dir / "audit.log";

  tsh::StructuredAuditLogger logger(path.string());
  logger.log_event("controller-abc", "exec", "ls -la", "ok");

  const auto lines = read_all_lines(path);
  std::map<std::string, std::string> fields;
  const bool passed = lines.size() == 1 &&
                      parse_json_object(lines.front(), &fields) &&
                      has_required_fields(fields) &&
                      fields["user"] == "controller-abc" &&
                      fields["action"] == "exec" &&
                      fields["resource"] == "ls -la" &&
                      fields["result"] == "ok";
  std::filesystem::remove_all(dir);
  return passed;
}

bool test_timestamp_format() {
  const auto dir = unique_temp_dir("tsh_audit_ts");
  std::filesystem::create_directories(dir);
  const auto path = dir / "audit.log";

  tsh::StructuredAuditLogger logger(path.string());
  logger.log_event("u", "a", "r", "ok");

  const auto lines = read_all_lines(path);
  std::map<std::string, std::string> fields;
  const std::regex timestamp_regex(
      R"(^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z$)");
  const bool passed = lines.size() == 1 &&
                      parse_json_object(lines.front(), &fields) &&
                      std::regex_match(fields["ts"], timestamp_regex);
  std::filesystem::remove_all(dir);
  return passed;
}

bool test_read_recent_returns_correct_number() {
  const auto dir = unique_temp_dir("tsh_audit_recent_count");
  std::filesystem::create_directories(dir);
  const auto path = dir / "audit.log";

  tsh::StructuredAuditLogger logger(path.string());
  logger.log_event("u", "a", "one", "ok");
  logger.log_event("u", "a", "two", "ok");
  logger.log_event("u", "a", "three", "ok");

  const auto lines = logger.read_recent(2);
  std::filesystem::remove_all(dir);
  return lines.size() == 2;
}

bool test_read_recent_chronological_order() {
  const auto dir = unique_temp_dir("tsh_audit_recent_order");
  std::filesystem::create_directories(dir);
  const auto path = dir / "audit.log";

  tsh::StructuredAuditLogger logger(path.string());
  logger.log_event("u", "a", "one", "ok");
  logger.log_event("u", "a", "two", "ok");
  logger.log_event("u", "a", "three", "ok");

  const auto lines = logger.read_recent(2);
  std::map<std::string, std::string> first;
  std::map<std::string, std::string> second;
  const bool passed = lines.size() == 2 &&
                      parse_json_object(lines[0], &first) &&
                      parse_json_object(lines[1], &second) &&
                      first["resource"] == "two" &&
                      second["resource"] == "three";
  std::filesystem::remove_all(dir);
  return passed;
}

bool test_thread_safety_writes_1000_valid_lines() {
  constexpr int kThreadCount = 20;
  constexpr int kEventsPerThread = 50;

  const auto dir = unique_temp_dir("tsh_audit_threads");
  std::filesystem::create_directories(dir);
  const auto path = dir / "audit.log";
  tsh::StructuredAuditLogger logger(path.string());

  std::atomic<int> ready{0};
  std::atomic<bool> start{false};
  std::vector<std::thread> threads;
  threads.reserve(kThreadCount);

  for (int thread_index = 0; thread_index < kThreadCount; ++thread_index) {
    threads.emplace_back([thread_index, &logger, &ready, &start]() {
      ready.fetch_add(1);
      while (!start.load()) {
        std::this_thread::yield();
      }
      for (int event_index = 0; event_index < kEventsPerThread;
           ++event_index) {
        logger.log_event("controller-" + std::to_string(thread_index), "exec",
                         "cmd-" + std::to_string(event_index), "ok");
      }
    });
  }

  while (ready.load() != kThreadCount) {
    std::this_thread::yield();
  }
  start = true;
  for (auto &thread : threads) {
    thread.join();
  }

  const auto lines = read_all_lines(path);
  bool passed = lines.size() == kThreadCount * kEventsPerThread;
  for (const auto &line : lines) {
    passed = passed && valid_audit_line(line);
  }

  std::filesystem::remove_all(dir);
  return passed;
}

bool test_nonexistent_directory_path_does_not_crash_and_prints_stderr() {
  const auto dir = unique_temp_dir("tsh_audit_missing");
  const auto path = dir / "missing" / "audit.log";

  std::ostringstream captured;
  std::streambuf *old = std::cerr.rdbuf(captured.rdbuf());
  tsh::StructuredAuditLogger logger(path.string());
  logger.log_event("u", "a", "r", "ok");
  std::cerr.rdbuf(old);

  std::filesystem::remove_all(dir);
  return !captured.str().empty();
}

bool test_read_recent_on_empty_file_returns_empty_vector() {
  const auto dir = unique_temp_dir("tsh_audit_empty");
  std::filesystem::create_directories(dir);
  const auto path = dir / "audit.log";
  {
    std::ofstream out(path);
  }

  tsh::StructuredAuditLogger logger(path.string());
  const auto lines = logger.read_recent(10);
  std::filesystem::remove_all(dir);
  return lines.empty();
}

bool test_read_recent_max_greater_than_contents_returns_all() {
  const auto dir = unique_temp_dir("tsh_audit_all");
  std::filesystem::create_directories(dir);
  const auto path = dir / "audit.log";

  tsh::StructuredAuditLogger logger(path.string());
  logger.log_event("u", "a", "one", "ok");
  logger.log_event("u", "a", "two", "ok");

  const auto lines = logger.read_recent(100);
  std::filesystem::remove_all(dir);
  return lines.size() == 2;
}

bool run_test(const std::string &name, bool (*test)()) {
  const bool passed = test();
  std::cout << (passed ? "PASS" : "FAIL") << ' ' << name << '\n';
  return passed;
}

} // namespace

int main() {
  bool all_passed = true;
  all_passed &=
      run_test("log_event_writes_line_to_file", test_log_event_writes_line_to_file);
  all_passed &= run_test("written_line_is_valid_json_with_fields",
                         test_written_line_is_valid_json_with_fields);
  all_passed &= run_test("timestamp_format", test_timestamp_format);
  all_passed &= run_test("read_recent_returns_correct_number",
                         test_read_recent_returns_correct_number);
  all_passed &= run_test("read_recent_chronological_order",
                         test_read_recent_chronological_order);
  all_passed &= run_test("thread_safety_writes_1000_valid_lines",
                         test_thread_safety_writes_1000_valid_lines);
  all_passed &= run_test(
      "nonexistent_directory_path_does_not_crash_and_prints_stderr",
      test_nonexistent_directory_path_does_not_crash_and_prints_stderr);
  all_passed &= run_test("read_recent_on_empty_file_returns_empty_vector",
                         test_read_recent_on_empty_file_returns_empty_vector);
  all_passed &=
      run_test("read_recent_max_greater_than_contents_returns_all",
               test_read_recent_max_greater_than_contents_returns_all);

  return all_passed ? 0 : 1;
}
