#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace tsh {

class NonceGate {
public:
  enum class CheckResult { Accepted, InvalidOrExpired, Replayed, CacheFull };

  static std::string generate_nonce();
  static std::vector<uint8_t>
  sign_nonce(const std::string &nonce,
             const std::vector<uint8_t> &ed25519_private_key);
  static bool verify_nonce(const std::string &nonce,
                           const std::vector<uint8_t> &signature,
                           const std::vector<uint8_t> &ed25519_public_key);

  bool check_and_record(const std::string &nonce);
  CheckResult check_and_record_with_reason(const std::string &nonce);
  void prune_expired();
  bool cache_full() const;

private:
  std::unordered_set<std::string> seen_nonces_;
  std::deque<std::pair<std::chrono::steady_clock::time_point, std::string>>
      nonce_timeline_;
  mutable std::mutex mutex_;
};

} // namespace tsh
