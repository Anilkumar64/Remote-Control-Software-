#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <iostream>
#include <openssl/evp.h>
#include <regex>
#include <string>
#include <thread>
#include <vector>

#define private public
#include "common/NonceGate.h"
#undef private

namespace {

struct Ed25519KeyPair {
  std::vector<uint8_t> private_key;
  std::vector<uint8_t> public_key;
};

uint64_t now_ms() {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

std::string nonce_with_timestamp(uint64_t timestamp_ms) {
  return "00000000-0000-4000-8000-000000000001." +
         std::to_string(timestamp_ms);
}

std::string nonce_with_timestamp(uint64_t timestamp_ms, int suffix) {
  char suffix_text[13] = {};
  std::snprintf(suffix_text, sizeof(suffix_text), "%012x",
                static_cast<unsigned int>(suffix));
  return "00000000-0000-4000-8000-" + std::string(suffix_text) + "." +
         std::to_string(timestamp_ms);
}

bool generate_keypair(Ed25519KeyPair &keys) {
  EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
  if (!ctx) {
    return false;
  }

  EVP_PKEY *key = nullptr;
  const bool generated =
      EVP_PKEY_keygen_init(ctx) == 1 && EVP_PKEY_keygen(ctx, &key) == 1;
  EVP_PKEY_CTX_free(ctx);
  if (!generated || !key) {
    EVP_PKEY_free(key);
    return false;
  }

  keys.private_key.resize(32);
  keys.public_key.resize(32);
  std::size_t private_len = keys.private_key.size();
  std::size_t public_len = keys.public_key.size();
  const bool ok =
      EVP_PKEY_get_raw_private_key(key, keys.private_key.data(),
                                   &private_len) == 1 &&
      EVP_PKEY_get_raw_public_key(key, keys.public_key.data(), &public_len) ==
          1 &&
      private_len == keys.private_key.size() &&
      public_len == keys.public_key.size();

  EVP_PKEY_free(key);
  return ok;
}

bool test_generate_nonce_format_and_timestamp() {
  const uint64_t before = now_ms();
  const std::string nonce = tsh::NonceGate::generate_nonce();
  const uint64_t after = now_ms();

  const std::regex format(
      "^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-"
      "[0-9a-f]{12}\\.[0-9]+$");
  if (!std::regex_match(nonce, format)) {
    return false;
  }

  const auto dot = nonce.rfind('.');
  const uint64_t timestamp = std::stoull(nonce.substr(dot + 1U));
  return timestamp >= before && timestamp <= after;
}

bool test_sign_nonce_produces_64_byte_signature() {
  Ed25519KeyPair keys;
  if (!generate_keypair(keys)) {
    return false;
  }

  const auto signature =
      tsh::NonceGate::sign_nonce(tsh::NonceGate::generate_nonce(),
                                 keys.private_key);
  return signature.size() == 64U;
}

bool test_verify_nonce_accepts_valid_and_rejects_tampered() {
  Ed25519KeyPair keys;
  if (!generate_keypair(keys)) {
    return false;
  }

  const std::string nonce = tsh::NonceGate::generate_nonce();
  const auto signature = tsh::NonceGate::sign_nonce(nonce, keys.private_key);
  return tsh::NonceGate::verify_nonce(nonce, signature, keys.public_key) &&
         !tsh::NonceGate::verify_nonce(nonce + "x", signature,
                                       keys.public_key);
}

bool test_verify_nonce_rejects_wrong_public_key() {
  Ed25519KeyPair signer;
  Ed25519KeyPair wrong;
  if (!generate_keypair(signer) || !generate_keypair(wrong)) {
    return false;
  }

  const std::string nonce = tsh::NonceGate::generate_nonce();
  const auto signature = tsh::NonceGate::sign_nonce(nonce, signer.private_key);
  return !tsh::NonceGate::verify_nonce(nonce, signature, wrong.public_key);
}

bool test_check_and_record_accepts_fresh_nonce() {
  tsh::NonceGate gate;
  return gate.check_and_record(tsh::NonceGate::generate_nonce());
}

bool test_check_and_record_rejects_replay() {
  tsh::NonceGate gate;
  const std::string nonce = tsh::NonceGate::generate_nonce();
  return gate.check_and_record(nonce) && !gate.check_and_record(nonce);
}

bool test_check_and_record_rejects_31_seconds_past() {
  tsh::NonceGate gate;
  return !gate.check_and_record(nonce_with_timestamp(now_ms() - 31000U));
}

bool test_check_and_record_rejects_31_seconds_future() {
  tsh::NonceGate gate;
  return !gate.check_and_record(nonce_with_timestamp(now_ms() + 31000U));
}

bool test_check_and_record_accepts_29_seconds_past() {
  tsh::NonceGate gate;
  return gate.check_and_record(nonce_with_timestamp(now_ms() - 29000U));
}

bool test_prune_expired_removes_old_nonces() {
  tsh::NonceGate gate;
  const std::string nonce = tsh::NonceGate::generate_nonce();
  if (!gate.check_and_record(nonce) || gate.nonce_timeline_.empty()) {
    return false;
  }

  gate.nonce_timeline_.front().first =
      std::chrono::steady_clock::now() - std::chrono::seconds(301);
  gate.prune_expired();

  return gate.seen_nonces_.empty() && gate.nonce_timeline_.empty() &&
         gate.check_and_record(nonce);
}

bool test_thread_safety_unique_nonces() {
  constexpr int kThreads = 10;
  tsh::NonceGate gate;
  std::vector<std::string> nonces;
  nonces.reserve(kThreads);
  const uint64_t timestamp = now_ms();
  for (int i = 0; i < kThreads; ++i) {
    nonces.push_back(nonce_with_timestamp(timestamp, i + 1));
  }

  std::atomic<int> waiting{0};
  std::atomic<bool> start{false};
  std::vector<int> results(kThreads, 0);
  std::vector<std::thread> threads;
  threads.reserve(kThreads);

  for (int i = 0; i < kThreads; ++i) {
    threads.emplace_back([&, i] {
      ++waiting;
      while (!start.load()) {
        std::this_thread::yield();
      }
      results[static_cast<std::size_t>(i)] =
          gate.check_and_record(nonces[static_cast<std::size_t>(i)]) ? 1 : 0;
    });
  }

  while (waiting.load() != kThreads) {
    std::this_thread::yield();
  }
  start = true;

  for (auto &thread : threads) {
    thread.join();
  }

  for (const int result : results) {
    if (result != 1) {
      return false;
    }
  }
  return gate.seen_nonces_.size() == static_cast<std::size_t>(kThreads);
}

bool run_test(const std::string &name, bool (*test)()) {
  const bool passed = test();
  std::cout << (passed ? "PASS" : "FAIL") << " " << name << '\n';
  return passed;
}

} // namespace

int main() {
  bool all_passed = true;
  all_passed &= run_test("generate_nonce_format_and_timestamp",
                         test_generate_nonce_format_and_timestamp);
  all_passed &= run_test("sign_nonce_produces_64_byte_signature",
                         test_sign_nonce_produces_64_byte_signature);
  all_passed &= run_test("verify_nonce_accepts_valid_and_rejects_tampered",
                         test_verify_nonce_accepts_valid_and_rejects_tampered);
  all_passed &= run_test("verify_nonce_rejects_wrong_public_key",
                         test_verify_nonce_rejects_wrong_public_key);
  all_passed &= run_test("check_and_record_accepts_fresh_nonce",
                         test_check_and_record_accepts_fresh_nonce);
  all_passed &= run_test("check_and_record_rejects_replay",
                         test_check_and_record_rejects_replay);
  all_passed &= run_test("check_and_record_rejects_31_seconds_past",
                         test_check_and_record_rejects_31_seconds_past);
  all_passed &= run_test("check_and_record_rejects_31_seconds_future",
                         test_check_and_record_rejects_31_seconds_future);
  all_passed &= run_test("check_and_record_accepts_29_seconds_past",
                         test_check_and_record_accepts_29_seconds_past);
  all_passed &= run_test("prune_expired_removes_old_nonces",
                         test_prune_expired_removes_old_nonces);
  all_passed &= run_test("thread_safety_unique_nonces",
                         test_thread_safety_unique_nonces);
  return all_passed ? 0 : 1;
}
