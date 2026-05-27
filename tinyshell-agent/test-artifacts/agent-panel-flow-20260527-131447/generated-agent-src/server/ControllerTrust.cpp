#include "ControllerTrust.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <unistd.h>
#include <vector>

namespace tsh {
namespace {

std::shared_mutex g_trust_mutex;
std::unordered_set<std::string> g_trust_cache;
bool g_cache_valid = false;
std::mutex g_public_key_mutex; // FIX: cache mutation signing key reads.
std::vector<uint8_t> g_public_key_cache; // FIX: avoid disk I/O on every mutation verification.
bool g_public_key_cache_valid = false; // FIX: remember first successful key load.
bool g_public_key_missing_logged = false; // FIX: log missing key once without spamming hot path.

std::filesystem::path registry_path() {
  if (const char *override_path = std::getenv("TSH_TRUSTED_CONTROLLERS_PATH")) {
    if (*override_path != '\0') {
      return override_path;
    }
  }
  return "/etc/tsh/trusted_controllers.txt";
}

std::string trim(const std::string &value) {
  std::size_t first = 0;
  while (first < value.size() &&
         std::isspace(static_cast<unsigned char>(value[first]))) {
    ++first;
  }

  std::size_t last = value.size();
  while (last > first &&
         std::isspace(static_cast<unsigned char>(value[last - 1]))) {
    --last;
  }

  return value.substr(first, last - first);
}

std::vector<std::string> read_all_locked() {
  std::vector<std::string> ids;
  std::ifstream in(registry_path());
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    if (!line.empty()) {
      ids.push_back(line);
    }
  }
  return ids;
}

void rebuild_cache_locked() {
  g_trust_cache.clear();
  for (const auto &id : read_all_locked()) {
    if (!id.empty())
      g_trust_cache.insert(id);
  }
  g_cache_valid = true;
}

void write_all_atomic_locked(const std::vector<std::string> &ids) {
  const std::filesystem::path path = registry_path();
  const std::filesystem::path parent = path.parent_path();
  if (!parent.empty()) {
    std::filesystem::create_directories(parent);
  }

  const std::filesystem::path tmp =
      path.string() + ".tmp." + std::to_string(static_cast<long long>(getpid()));
  {
    std::ofstream out(tmp, std::ios::trunc);
    if (!out) {
      throw std::runtime_error("could not open temporary trust registry");
    }
    for (const auto &id : ids) {
      out << id << '\n';
    }
    out.flush();
    if (!out) {
      throw std::runtime_error("could not write temporary trust registry");
    }
  }

  std::filesystem::rename(tmp, path);
}

} // namespace

bool ControllerTrust::is_trusted(const std::string &controller_id) {
  {
    std::shared_lock<std::shared_mutex> lock(g_trust_mutex);
    if (g_cache_valid)
      return g_trust_cache.find(controller_id) != g_trust_cache.end();
  }
  std::unique_lock<std::shared_mutex> lock(g_trust_mutex);
  if (!g_cache_valid)
    rebuild_cache_locked();
  return g_trust_cache.find(controller_id) != g_trust_cache.end();
}

void ControllerTrust::trust(const std::string &controller_id) {
  const std::string id = trim(controller_id);
  if (id.empty()) {
    return;
  }

  std::unique_lock<std::shared_mutex> lock(g_trust_mutex);
  auto ids = read_all_locked();
  if (std::find(ids.begin(), ids.end(), id) == ids.end()) {
    ids.push_back(id);
    write_all_atomic_locked(ids);
  }
  g_cache_valid = false;
  rebuild_cache_locked();
}

bool ControllerTrust::approve_interactively(const std::string &controller_id,
                                            const std::string &agent_id) {
  if (!isatty(STDIN_FILENO)) {
    return false;
  }

  std::cout << "Trust controller '" << controller_id << "' for agent '"
            << agent_id << "'? [y/N] " << std::flush;

  std::string answer;
  if (!std::getline(std::cin, answer)) {
    return false;
  }

  answer = trim(answer);
  std::transform(answer.begin(), answer.end(), answer.begin(),
                 [](unsigned char ch) {
                   return static_cast<char>(std::tolower(ch));
                 });
  return answer == "y" || answer == "yes";
}

std::vector<std::string> ControllerTrust::list_trusted() {
  std::shared_lock<std::shared_mutex> lock(g_trust_mutex);
  return read_all_locked();
}

std::vector<uint8_t> ControllerTrust::controller_public_key() {
  {
    std::lock_guard<std::mutex> lock(g_public_key_mutex); // FIX: protect cached public key.
    if (g_public_key_cache_valid) // FIX: fast path for repeated mutation verification.
      return g_public_key_cache; // FIX: return cached successful read.
  }
  auto from_hex = [](const std::string &text) {
    auto hex_value = [](char ch) {
      if (ch >= '0' && ch <= '9')
        return ch - '0';
      if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
      if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
      return -1;
    };
    std::string compact;
    for (unsigned char ch : text) {
      if (std::isxdigit(ch))
        compact.push_back(static_cast<char>(ch));
      else if (!std::isspace(ch))
        return std::vector<uint8_t>{};
    }
    if (compact.size() != 64U)
      return std::vector<uint8_t>{};
    std::vector<uint8_t> out(32U);
    for (std::size_t i = 0; i < out.size(); ++i) {
      const int hi = hex_value(compact[i * 2U]);
      const int lo = hex_value(compact[i * 2U + 1U]);
      if (hi < 0 || lo < 0)
        return std::vector<uint8_t>{};
      out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return out;
  };

  if (const char *raw = std::getenv("TSH_CONTROLLER_PUBLIC_KEY")) {
    auto key = from_hex(raw);
    if (!key.empty()) {
      std::lock_guard<std::mutex> lock(g_public_key_mutex); // FIX: cache env-provided key after validation.
      g_public_key_cache = key; // FIX: reuse key for later mutation checks.
      g_public_key_cache_valid = true; // FIX: mark cache populated.
      return key;
    }
  }
  if (const char *path = std::getenv("TSH_CONTROLLER_PUBLIC_KEY_FILE")) {
    std::ifstream input(path);
    if (input) {
      std::string contents((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
      auto key = from_hex(contents);
      if (!key.empty()) {
        std::lock_guard<std::mutex> lock(g_public_key_mutex); // FIX: cache file-provided key after validation.
        g_public_key_cache = key; // FIX: reuse key for later mutation checks.
        g_public_key_cache_valid = true; // FIX: mark cache populated.
        return key;
      }
    }
  }
  std::ifstream input("/etc/tsh/controller_ed25519.pub");
  if (!input) {
    std::lock_guard<std::mutex> lock(g_public_key_mutex); // FIX: serialize one-time missing-key log.
    if (!g_public_key_missing_logged) { // FIX: avoid logging on every rejected mutation.
      std::cerr << "[MutationReceiver] controller public key not found -- all controller-signed mutations will be rejected\n"; // FIX: explain bad_signature root cause.
      g_public_key_missing_logged = true; // FIX: suppress repeated missing-key diagnostics.
    }
    return {};
  }
  std::string contents((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
  auto key = from_hex(contents); // FIX: validate default key file contents before caching.
  if (!key.empty()) { // FIX: cache only successful reads.
    std::lock_guard<std::mutex> lock(g_public_key_mutex); // FIX: protect cache update.
    g_public_key_cache = key; // FIX: reuse key for later mutation checks.
    g_public_key_cache_valid = true; // FIX: mark cache populated.
  }
  return key; // FIX: preserve previous empty-on-invalid behavior.
}

void ControllerTrust::revoke(const std::string &controller_id) {
  std::unique_lock<std::shared_mutex> lock(g_trust_mutex);
  auto ids = read_all_locked();
  ids.erase(std::remove(ids.begin(), ids.end(), controller_id), ids.end());
  write_all_atomic_locked(ids);
  g_cache_valid = false;
  rebuild_cache_locked();
}

} // namespace tsh
