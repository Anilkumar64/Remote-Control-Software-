#include "server/AgentIdentity.h"

#include <chrono>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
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

void set_identity_path(const std::filesystem::path &path) {
  setenv("TSH_IDENTITY_PATH", path.string().c_str(), 1);
  unsetenv("TSH_AGENT_NAME");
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
  return fields.count("agent_id") == 1 && fields.count("pairing_code") == 1 &&
         fields.count("hostname") == 1 && fields.count("platform") == 1 &&
         fields.count("created_at") == 1;
}

bool test_load_metadata_generates_identity_when_file_does_not_exist() {
  const auto dir = unique_temp_dir("tsh_identity_generate");
  const auto path = dir / "agent_identity.json";
  set_identity_path(path);

  const tsh::AgentMetadata meta = tsh::AgentIdentity::load_metadata();
  const bool passed = std::filesystem::exists(path) && !meta.agent_id.empty() &&
                      !meta.pairing_code.empty() && !meta.hostname.empty() &&
                      !meta.platform.empty() && !meta.created_at.empty();
  std::filesystem::remove_all(dir);
  unsetenv("TSH_IDENTITY_PATH");
  return passed;
}

bool test_load_metadata_returns_same_identity_on_second_call() {
  const auto dir = unique_temp_dir("tsh_identity_same");
  const auto path = dir / "agent_identity.json";
  set_identity_path(path);

  const tsh::AgentMetadata first = tsh::AgentIdentity::load_metadata();
  const tsh::AgentMetadata second = tsh::AgentIdentity::load_metadata();
  const bool passed = first.agent_id == second.agent_id &&
                      first.pairing_code == second.pairing_code;
  std::filesystem::remove_all(dir);
  unsetenv("TSH_IDENTITY_PATH");
  return passed;
}

bool test_generated_agent_id_matches_uuid_v4_format() {
  const auto dir = unique_temp_dir("tsh_identity_uuid");
  const auto path = dir / "agent_identity.json";
  set_identity_path(path);

  const tsh::AgentMetadata meta = tsh::AgentIdentity::load_metadata();
  const std::regex uuid_v4(
      R"(^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$)");
  const bool passed = std::regex_match(meta.agent_id, uuid_v4);
  std::filesystem::remove_all(dir);
  unsetenv("TSH_IDENTITY_PATH");
  return passed;
}

bool test_generated_pairing_code_is_8_uppercase_alphanumeric_characters() {
  const auto dir = unique_temp_dir("tsh_identity_pairing");
  const auto path = dir / "agent_identity.json";
  set_identity_path(path);

  const tsh::AgentMetadata meta = tsh::AgentIdentity::load_metadata();
  const std::regex pairing_code(R"(^[A-Z0-9]{8}$)");
  const bool passed = std::regex_match(meta.pairing_code, pairing_code);
  std::filesystem::remove_all(dir);
  unsetenv("TSH_IDENTITY_PATH");
  return passed;
}

bool test_format_json_returns_valid_json_with_all_required_fields() {
  tsh::AgentMetadata meta;
  meta.agent_id = "123e4567-e89b-42d3-a456-426614174000";
  meta.pairing_code = "ABCD1234";
  meta.hostname = "host";
  meta.platform = "Linux 1.2.3";
  meta.created_at = "2026-05-23T10:30:00Z";

  const std::string json = tsh::AgentIdentity::format_json(meta);
  std::map<std::string, std::string> fields;
  return parse_json_object(json, &fields) && has_required_fields(fields) &&
         fields["agent_id"] == meta.agent_id &&
         fields["pairing_code"] == meta.pairing_code &&
         fields["hostname"] == meta.hostname &&
         fields["platform"] == meta.platform &&
         fields["created_at"] == meta.created_at;
}

bool test_save_metadata_writes_file_that_load_metadata_can_read_back() {
  const auto dir = unique_temp_dir("tsh_identity_save");
  const auto path = dir / "agent_identity.json";
  set_identity_path(path);

  tsh::AgentMetadata meta;
  meta.agent_id = "123e4567-e89b-42d3-a456-426614174000";
  meta.pairing_code = "ZXCV9876";
  meta.hostname = "saved-host";
  meta.platform = "Linux saved";
  meta.created_at = "2026-05-23T10:30:00Z";

  tsh::AgentIdentity::save_metadata(meta);
  const tsh::AgentMetadata loaded = tsh::AgentIdentity::load_metadata();
  const bool passed = loaded.agent_id == meta.agent_id &&
                      loaded.pairing_code == meta.pairing_code &&
                      loaded.hostname == meta.hostname &&
                      loaded.platform == meta.platform &&
                      loaded.created_at == meta.created_at;
  std::filesystem::remove_all(dir);
  unsetenv("TSH_IDENTITY_PATH");
  return passed;
}

bool test_concurrent_calls_return_identical_agent_id() {
  constexpr int kThreadCount = 5;
  const auto dir = unique_temp_dir("tsh_identity_concurrent");
  const auto path = dir / "agent_identity.json";
  set_identity_path(path);

  std::vector<tsh::AgentMetadata> results(kThreadCount);
  std::vector<std::thread> threads;
  threads.reserve(kThreadCount);
  for (int i = 0; i < kThreadCount; ++i) {
    threads.emplace_back([i, &results]() {
      results[static_cast<std::size_t>(i)] = tsh::AgentIdentity::load_metadata();
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }

  bool passed = !results.front().agent_id.empty();
  for (const auto &meta : results) {
    passed = passed && meta.agent_id == results.front().agent_id;
  }

  std::filesystem::remove_all(dir);
  unsetenv("TSH_IDENTITY_PATH");
  return passed;
}

bool run_test(const std::string &name, bool (*test)()) {
  const bool passed = test();
  std::cout << (passed ? "PASS" : "FAIL") << ' ' << name << '\n';
  return passed;
}

} // namespace

int main() {
  bool all_passed = true;
  all_passed &= run_test(
      "load_metadata_generates_identity_when_file_does_not_exist",
      test_load_metadata_generates_identity_when_file_does_not_exist);
  all_passed &= run_test("load_metadata_returns_same_identity_on_second_call",
                         test_load_metadata_returns_same_identity_on_second_call);
  all_passed &= run_test("generated_agent_id_matches_uuid_v4_format",
                         test_generated_agent_id_matches_uuid_v4_format);
  all_passed &= run_test(
      "generated_pairing_code_is_8_uppercase_alphanumeric_characters",
      test_generated_pairing_code_is_8_uppercase_alphanumeric_characters);
  all_passed &= run_test(
      "format_json_returns_valid_json_with_all_required_fields",
      test_format_json_returns_valid_json_with_all_required_fields);
  all_passed &= run_test(
      "save_metadata_writes_file_that_load_metadata_can_read_back",
      test_save_metadata_writes_file_that_load_metadata_can_read_back);
  all_passed &= run_test("concurrent_calls_return_identical_agent_id",
                         test_concurrent_calls_return_identical_agent_id);

  return all_passed ? 0 : 1;
}
