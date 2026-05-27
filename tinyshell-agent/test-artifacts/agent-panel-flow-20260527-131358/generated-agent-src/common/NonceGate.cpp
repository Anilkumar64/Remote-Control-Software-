#include "NonceGate.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <limits>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <string>

namespace {

constexpr std::chrono::milliseconds kSkewWindow(30000);
constexpr std::chrono::seconds kReplayCacheTtl(300);
constexpr std::size_t kMaxSeenNonces = 100000;
constexpr std::size_t kEd25519PublicKeySize = 32;
constexpr std::size_t kEd25519PrivateKeySeedSize = 32;
constexpr std::size_t kEd25519PrivateKeyExpandedSize = 64;
constexpr std::size_t kEd25519SignatureSize = 64;

uint64_t current_unix_time_ms() {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

bool parse_nonce_timestamp(const std::string &nonce, uint64_t &timestamp_ms) {
  const std::size_t dot = nonce.rfind('.');
  if (dot == std::string::npos || dot + 1U == nonce.size()) {
    return false;
  }

  uint64_t value = 0;
  for (std::size_t i = dot + 1U; i < nonce.size(); ++i) {
    const char ch = nonce[i];
    if (ch < '0' || ch > '9') {
      return false;
    }
    const uint64_t digit = static_cast<uint64_t>(ch - '0');
    if (value > (std::numeric_limits<uint64_t>::max() - digit) / 10U) {
      return false;
    }
    value = (value * 10U) + digit;
  }

  timestamp_ms = value;
  return true;
}

bool timestamp_within_skew(uint64_t timestamp_ms) {
  const uint64_t now_ms = current_unix_time_ms();
  const uint64_t skew_ms = static_cast<uint64_t>(kSkewWindow.count());
  if (timestamp_ms > now_ms) {
    return timestamp_ms - now_ms <= skew_ms;
  }
  return now_ms - timestamp_ms <= skew_ms;
}

std::string uuid_v4_from_random(std::array<uint8_t, 16> bytes) {
  bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0fU) | 0x40U);
  bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3fU) | 0x80U);

  char out[37] = {};
  std::snprintf(out, sizeof(out),
                "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
                "%02x%02x%02x%02x%02x%02x",
                static_cast<unsigned int>(bytes[0]),
                static_cast<unsigned int>(bytes[1]),
                static_cast<unsigned int>(bytes[2]),
                static_cast<unsigned int>(bytes[3]),
                static_cast<unsigned int>(bytes[4]),
                static_cast<unsigned int>(bytes[5]),
                static_cast<unsigned int>(bytes[6]),
                static_cast<unsigned int>(bytes[7]),
                static_cast<unsigned int>(bytes[8]),
                static_cast<unsigned int>(bytes[9]),
                static_cast<unsigned int>(bytes[10]),
                static_cast<unsigned int>(bytes[11]),
                static_cast<unsigned int>(bytes[12]),
                static_cast<unsigned int>(bytes[13]),
                static_cast<unsigned int>(bytes[14]),
                static_cast<unsigned int>(bytes[15]));
  return std::string(out);
}

void remove_oldest_entry(
    std::unordered_set<std::string> &seen,
    std::deque<std::pair<std::chrono::steady_clock::time_point, std::string>>
        &timeline) {
  if (timeline.empty()) {
    return;
  }
  seen.erase(timeline.front().second);
  timeline.pop_front();
}

void prune_expired_entries(
    std::unordered_set<std::string> &seen,
    std::deque<std::pair<std::chrono::steady_clock::time_point, std::string>>
        &timeline) {
  const auto cutoff = std::chrono::steady_clock::now() - kReplayCacheTtl;
  while (!timeline.empty() && timeline.front().first < cutoff) {
    remove_oldest_entry(seen, timeline);
  }
}

} // namespace

namespace tsh {

std::string NonceGate::generate_nonce() {
  std::array<uint8_t, 16> uuid_bytes = {};
  if (RAND_bytes(uuid_bytes.data(), static_cast<int>(uuid_bytes.size())) != 1) {
    return {};
  }

  return uuid_v4_from_random(uuid_bytes) + "." +
         std::to_string(current_unix_time_ms());
}

std::vector<uint8_t>
NonceGate::sign_nonce(const std::string &nonce,
                      const std::vector<uint8_t> &ed25519_private_key) {
  if (ed25519_private_key.size() != kEd25519PrivateKeySeedSize &&
      ed25519_private_key.size() != kEd25519PrivateKeyExpandedSize) {
    return {};
  }

  EVP_PKEY *key = EVP_PKEY_new_raw_private_key(
      EVP_PKEY_ED25519, nullptr, ed25519_private_key.data(),
      kEd25519PrivateKeySeedSize);
  if (!key) {
    return {};
  }

  EVP_MD_CTX *ctx = EVP_MD_CTX_new();
  if (!ctx) {
    EVP_PKEY_free(key);
    return {};
  }

  std::vector<uint8_t> signature(kEd25519SignatureSize);
  std::size_t signature_len = signature.size();
  const bool ok =
      EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, key) == 1 &&
      EVP_DigestSign(ctx, signature.data(), &signature_len,
                     reinterpret_cast<const uint8_t *>(nonce.data()),
                     nonce.size()) == 1 &&
      signature_len == kEd25519SignatureSize;

  EVP_MD_CTX_free(ctx);
  EVP_PKEY_free(key);

  if (!ok) {
    return {};
  }
  return signature;
}

bool NonceGate::verify_nonce(const std::string &nonce,
                             const std::vector<uint8_t> &signature,
                             const std::vector<uint8_t> &ed25519_public_key) {
  if (signature.size() != kEd25519SignatureSize ||
      ed25519_public_key.size() != kEd25519PublicKeySize) {
    return false;
  }

  EVP_PKEY *key = EVP_PKEY_new_raw_public_key(
      EVP_PKEY_ED25519, nullptr, ed25519_public_key.data(),
      ed25519_public_key.size());
  if (!key) {
    return false;
  }

  EVP_MD_CTX *ctx = EVP_MD_CTX_new();
  if (!ctx) {
    EVP_PKEY_free(key);
    return false;
  }

  const bool ok =
      EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, key) == 1 &&
      EVP_DigestVerify(ctx, signature.data(), signature.size(),
                       reinterpret_cast<const uint8_t *>(nonce.data()),
                       nonce.size()) == 1;

  EVP_MD_CTX_free(ctx);
  EVP_PKEY_free(key);
  return ok;
}

bool NonceGate::check_and_record(const std::string &nonce) {
  return check_and_record_with_reason(nonce) == CheckResult::Accepted;
}

NonceGate::CheckResult
NonceGate::check_and_record_with_reason(const std::string &nonce) {
  uint64_t timestamp_ms = 0;
  if (!parse_nonce_timestamp(nonce, timestamp_ms) ||
      !timestamp_within_skew(timestamp_ms)) {
    return CheckResult::InvalidOrExpired;
  }

  std::lock_guard<std::mutex> lock(mutex_);
  prune_expired_entries(seen_nonces_, nonce_timeline_);

  if (seen_nonces_.find(nonce) != seen_nonces_.end()) {
    return CheckResult::Replayed;
  }

  if (seen_nonces_.size() >= kMaxSeenNonces) {
    return CheckResult::CacheFull;
  }

  seen_nonces_.insert(nonce);
  nonce_timeline_.emplace_back(std::chrono::steady_clock::now(), nonce);
  return CheckResult::Accepted;
}

void NonceGate::prune_expired() {
  std::lock_guard<std::mutex> lock(mutex_);
  prune_expired_entries(seen_nonces_, nonce_timeline_);
}

bool NonceGate::cache_full() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return seen_nonces_.size() >= kMaxSeenNonces;
}

} // namespace tsh
