#include "RollbackStack.h"

#include "AgentIdentity.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <openssl/sha.h>
#include <sstream>
#include <thread>

namespace tsh {
namespace {

std::filesystem::path state_dir() {
  if (const char *home = std::getenv("HOME")) {
    if (*home != '\0')
      return std::filesystem::path(home) / ".tsh";
  }
  return std::filesystem::path(".tsh");
}

std::filesystem::path stack_path() { return state_dir() / "rollback_stack.json"; }

std::string sha256_hex(const std::string &body) {
  unsigned char digest[SHA256_DIGEST_LENGTH];
  SHA256(reinterpret_cast<const unsigned char *>(body.data()), body.size(),
         digest);
  std::ostringstream out;
  for (unsigned char c : digest)
    out << std::hex << std::setw(2) << std::setfill('0')
        << static_cast<int>(c);
  return out.str();
}

std::string escape_json(const std::string &value) {
  std::string out;
  for (char c : value) {
    if (c == '"' || c == '\\')
      out.push_back('\\');
    out.push_back(c);
  }
  return out;
}

std::string string_field(const std::string &body, const std::string &key) {
  const std::string needle = "\"" + key + "\"";
  const auto key_pos = body.find(needle);
  if (key_pos == std::string::npos)
    return {};
  const auto colon = body.find(':', key_pos + needle.size());
  const auto quote = body.find('"', colon == std::string::npos ? key_pos : colon);
  if (quote == std::string::npos)
    return {};
  std::string out;
  bool escaped = false;
  for (std::size_t i = quote + 1; i < body.size(); ++i) {
    const char c = body[i];
    if (escaped) {
      out.push_back(c);
      escaped = false;
    } else if (c == '\\') {
      escaped = true;
    } else if (c == '"') {
      return out;
    } else {
      out.push_back(c);
    }
  }
  return {};
}

int int_field(const std::string &body, const std::string &key, int fallback) {
  const std::string needle = "\"" + key + "\"";
  const auto key_pos = body.find(needle);
  if (key_pos == std::string::npos)
    return fallback;
  const auto colon = body.find(':', key_pos + needle.size());
  if (colon == std::string::npos)
    return fallback;
  const auto start = body.find_first_of("-0123456789", colon + 1);
  if (start == std::string::npos)
    return fallback;
  try {
    return std::stoi(body.substr(start));
  } catch (...) {
    return fallback;
  }
}

std::int64_t time_field(const std::string &body) {
  const std::string needle = "\"taken_at_ms\"";
  const auto key_pos = body.find(needle);
  if (key_pos == std::string::npos)
    return 0;
  const auto colon = body.find(':', key_pos + needle.size());
  if (colon == std::string::npos)
    return 0;
  const auto start = body.find_first_of("-0123456789", colon + 1);
  if (start == std::string::npos)
    return 0;
  try {
    return std::stoll(body.substr(start));
  } catch (...) {
    return 0;
  }
}

std::vector<std::string> snapshot_objects(const std::string &body) {
  std::vector<std::string> objects;
  const auto snapshots_key = body.find("\"snapshots\"");
  if (snapshots_key == std::string::npos)
    return objects;
  const auto array_begin = body.find('[', snapshots_key);
  if (array_begin == std::string::npos)
    return objects;

  bool in_string = false;
  bool escaped = false;
  int depth = 0;
  std::size_t object_begin = std::string::npos;
  for (std::size_t i = array_begin + 1; i < body.size(); ++i) {
    const char c = body[i];
    if (in_string) {
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '"') {
        in_string = false;
      }
      continue;
    }
    if (c == '"') {
      in_string = true;
      continue;
    }
    if (c == '{') {
      if (depth == 0)
        object_begin = i;
      ++depth;
      continue;
    }
    if (c == '}') {
      if (depth <= 0)
        return {};
      --depth;
      if (depth == 0 && object_begin != std::string::npos) {
        objects.push_back(body.substr(object_begin, i - object_begin + 1));
        object_begin = std::string::npos;
      }
      continue;
    }
    if (c == ']' && depth == 0)
      return objects;
  }
  return {};
}

} // namespace

RollbackStack::RollbackStack(StructuredAuditLogger *audit_logger) noexcept
    : audit_logger_(audit_logger) {
  load();
}

RollbackStack::~RollbackStack() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  persist_locked();
}

void RollbackStack::set_audit_logger(StructuredAuditLogger *audit_logger) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  audit_logger_ = audit_logger;
}

void RollbackStack::push(const AgentConfigSnapshot &snapshot) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  stack_.push_back(snapshot);
  while (stack_.size() > 5U)
    stack_.erase(stack_.begin());
  persist_locked();
}

std::optional<AgentConfigSnapshot> RollbackStack::pop() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  if (stack_.empty())
    return std::nullopt;
  AgentConfigSnapshot snapshot = stack_.back();
  stack_.pop_back();
  persist_locked();
  return snapshot;
}

void RollbackStack::restore_safe_defaults() noexcept {
  AgentConfigSnapshot snapshot;
  snapshot.snapshot_id = AgentIdentity::new_uuid();
  snapshot.taken_at = std::chrono::system_clock::now();
  const unsigned int hw = std::thread::hardware_concurrency();
  snapshot.worker_count = hw == 0 ? 2 : static_cast<int>(hw);
  snapshot.cache_size_pct = 100;
  snapshot.exec_rate_pct = 100;
  snapshot.applied_mutation_id = "safe_defaults";
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stack_.clear();
    stack_.push_back(snapshot);
    persist_locked();
  }
  log("worker_count=" + std::to_string(snapshot.worker_count), "restored");
  log("cache_size_pct=100", "restored");
  log("exec_rate_pct=100", "restored");
}

void RollbackStack::load() noexcept {
  std::ifstream input(stack_path());
  if (!input)
    return;
  std::string checksum_line;
  if (!std::getline(input, checksum_line)) {
    restore_safe_defaults();
    return;
  }
  std::string body((std::istreambuf_iterator<char>(input)),
                   std::istreambuf_iterator<char>());
  if (checksum_line != sha256_hex(body)) {
    log("rollback stack checksum failed", "corrupt");
    restore_safe_defaults();
    return;
	  }
	  std::vector<AgentConfigSnapshot> loaded;
	  for (const std::string &obj : snapshot_objects(body)) {
	    AgentConfigSnapshot s;
	    s.snapshot_id = string_field(obj, "snapshot_id");
    s.worker_count = int_field(obj, "worker_count", 0);
    s.cache_size_pct = int_field(obj, "cache_size_pct", 100);
    s.exec_rate_pct = int_field(obj, "exec_rate_pct", 100);
    s.applied_mutation_id = string_field(obj, "applied_mutation_id");
	    s.taken_at =
	        std::chrono::system_clock::time_point(std::chrono::milliseconds(time_field(obj)));
	    if (!s.snapshot_id.empty())
	      loaded.push_back(s);
	  }
  while (loaded.size() > 5U)
    loaded.erase(loaded.begin());
  std::lock_guard<std::mutex> lock(mutex_);
  stack_ = std::move(loaded);
}

void RollbackStack::persist_locked() const noexcept {
  try {
    std::error_code ec;
    std::filesystem::create_directories(state_dir(), ec);
    if (ec)
      return;
    std::ostringstream body;
    body << "{\"snapshots\":[";
    for (std::size_t i = 0; i < stack_.size(); ++i) {
      const auto &s = stack_[i];
      const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                          s.taken_at.time_since_epoch())
                          .count();
      if (i != 0)
        body << ',';
      body << "{\"snapshot_id\":\"" << escape_json(s.snapshot_id)
           << "\",\"taken_at_ms\":" << ms
           << ",\"worker_count\":" << s.worker_count
           << ",\"cache_size_pct\":" << s.cache_size_pct
           << ",\"exec_rate_pct\":" << s.exec_rate_pct
           << ",\"applied_mutation_id\":\""
           << escape_json(s.applied_mutation_id) << "\"}";
    }
    body << "]}";
    const std::string payload = body.str();
    std::ofstream out(stack_path(), std::ios::trunc);
    if (!out)
      return;
    out << sha256_hex(payload) << '\n' << payload;
    out.flush();
  } catch (...) {
  }
}

void RollbackStack::log(const std::string &detail,
                        const std::string &result) const noexcept {
  if (audit_logger_)
    audit_logger_->log_event("system", "rollback_stack", detail, result);
  else
    std::cerr << "[RollbackStack] " << result << ": " << detail << "\n";
}

} // namespace tsh
