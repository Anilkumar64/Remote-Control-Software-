#include "MutationReceiver.h"

#include "ControllerTrust.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <openssl/evp.h>
#include <sstream>
#include <vector>

namespace tsh {
namespace {

std::string json_escape(const std::string &value) {
  std::string out;
  for (char c : value) {
    if (c == '"' || c == '\\')
      out.push_back('\\');
    out.push_back(c);
  }
  return out;
}

std::string json_string_field(const std::string &body, const std::string &key) {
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

double json_number_field(const std::string &body, const std::string &key,
                         double fallback) {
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
  const auto end = body.find_first_not_of("0123456789.eE+-", start);
  try {
    return std::stod(body.substr(start, end - start));
  } catch (...) {
    return fallback;
  }
}

std::vector<uint8_t> base64_decode(const std::string &text) {
  static constexpr unsigned char kBad = 255;
  std::array<unsigned char, 256> table{};
  table.fill(kBad);
  const std::string alphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for (std::size_t i = 0; i < alphabet.size(); ++i)
    table[static_cast<unsigned char>(alphabet[i])] = static_cast<unsigned char>(i);
  std::vector<uint8_t> out;
  int val = 0;
  int bits = -8;
  for (unsigned char c : text) {
    if (std::isspace(c))
      continue;
    if (c == '=')
      break;
    if (table[c] == kBad)
      return {};
    val = (val << 6) + table[c];
    bits += 6;
    if (bits >= 0) {
      out.push_back(static_cast<uint8_t>((val >> bits) & 0xff));
      bits -= 8;
    }
  }
  return out;
}

bool contains_excluded(const std::string &value) {
  static constexpr const char *kExcluded[] = {
      "SecureChannel", "ControllerTrust", "AgentEnrollment", "NonceGate",
      "AgentIdentity", "ControllerTrust"};
  return std::any_of(std::begin(kExcluded), std::end(kExcluded),
                     [&](const char *name) {
                       return value.find(name) != std::string::npos;
                     });
}

} // namespace

MutationReceiver::MutationReceiver(ShadowRunner *shadow_runner,
                                   PerformanceSampler *sampler,
                                   StructuredAuditLogger *audit_logger) noexcept
    : shadow_runner_(shadow_runner), sampler_(sampler),
      audit_logger_(audit_logger) {}

std::string MutationReceiver::handle_post(const std::string &body,
                                          int *status) noexcept {
  PendingMutation mutation;
  mutation.mutation_id = json_string_field(body, "mutation_id");
  mutation.rule_id = json_string_field(body, "rule_id");
  mutation.action = json_string_field(body, "action");
  mutation.delta = static_cast<float>(json_number_field(body, "delta", NAN));
  mutation.signature = base64_decode(json_string_field(body, "signature"));
  mutation.created_at = std::chrono::system_clock::now();
  mutation.controller_signed = true;

  if (mutation.mutation_id.empty() || mutation.rule_id.empty() ||
      mutation.action.empty() || std::isnan(mutation.delta) ||
      mutation.signature.empty()) {
    *status = 400;
    log_rejected("malformed mutation request", "bad_request");
    return "{\"error\":\"bad_request\"}";
  }
  if (references_excluded_component(mutation)) {
    *status = 400;
    log_rejected(mutation.mutation_id, "excluded_component");
    return "{\"error\":\"excluded_component\"}";
  }
  const std::string payload = mutation.mutation_id + "|" + mutation.action +
                              "|" + std::to_string(mutation.delta);
  if (!verify_signature(mutation, payload)) {
    *status = 403;
    log_rejected(mutation.mutation_id, "bad_signature");
    return "{\"error\":\"bad_signature\"}";
  }
  if (shadow_runner_)
    shadow_runner_->submit(mutation, sampler_);
  *status = 202;
  return "{\"status\":\"queued\",\"mutation_id\":\"" +
         json_escape(mutation.mutation_id) + "\"}";
}

bool MutationReceiver::references_excluded_component(
    const PendingMutation &mutation) noexcept {
  return contains_excluded(mutation.mutation_id) ||
         contains_excluded(mutation.rule_id) || contains_excluded(mutation.action);
}

bool MutationReceiver::verify_signature(
    const PendingMutation &mutation, const std::string &payload) const noexcept {
  const auto public_key = ControllerTrust::controller_public_key();
  if (public_key.empty() || mutation.signature.empty())
    return false;
  EVP_PKEY *key = EVP_PKEY_new_raw_public_key(
      EVP_PKEY_ED25519, nullptr, public_key.data(), public_key.size());
  if (!key)
    return false;
  EVP_MD_CTX *ctx = EVP_MD_CTX_new();
  if (!ctx) {
    EVP_PKEY_free(key);
    return false;
  }
  const bool ok =
      EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, key) == 1 &&
      EVP_DigestVerify(ctx, mutation.signature.data(), mutation.signature.size(),
                       reinterpret_cast<const uint8_t *>(payload.data()),
                       payload.size()) == 1;
  EVP_MD_CTX_free(ctx);
  EVP_PKEY_free(key);
  return ok;
}

void MutationReceiver::log_rejected(const std::string &detail,
                                    const std::string &result) const noexcept {
  if (audit_logger_)
    audit_logger_->log_event("controller", "mutate_rejected", detail, result);
}

} // namespace tsh
