#include "SecureChannel.h"

#include <array>
#include <cerrno>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <map>
#include <openssl/err.h>
#include <poll.h>
#include <utility>

namespace {

constexpr uint32_t kMaxFrameLength = 1024U * 1024U;
constexpr std::size_t kEd25519PublicKeySize = 32U;
constexpr std::size_t kEd25519PrivateKeySeedSize = 32U;
constexpr std::size_t kEd25519PrivateKeyExpandedSize = 64U;

tsh::NonceGate g_server_nonce_gate;

const char *env_or_default(const char *name, const char *fallback) {
  const char *value = std::getenv(name);
  return value ? value : fallback;
}

void free_ssl_objects(SSL *&ssl, SSL_CTX *&ctx) {
  if (ssl) {
    SSL_free(ssl);
    ssl = nullptr;
  }
  if (ctx) {
    SSL_CTX_free(ctx);
    ctx = nullptr;
  }
}

bool load_certificate_and_key(SSL_CTX *ctx, const char *cert_path,
                              const char *key_path) {
  return SSL_CTX_use_certificate_file(ctx, cert_path, SSL_FILETYPE_PEM) == 1 &&
         SSL_CTX_use_PrivateKey_file(ctx, key_path, SSL_FILETYPE_PEM) == 1 &&
         SSL_CTX_check_private_key(ctx) == 1;
}

bool trust_certificate_path(SSL_CTX *ctx, const char *cert_path) {
  return SSL_CTX_load_verify_locations(ctx, cert_path, nullptr) == 1;
}

int hex_value(char ch) {
  if (ch >= '0' && ch <= '9') {
    return ch - '0';
  }
  if (ch >= 'a' && ch <= 'f') {
    return ch - 'a' + 10;
  }
  if (ch >= 'A' && ch <= 'F') {
    return ch - 'A' + 10;
  }
  return -1;
}

bool append_utf8(uint32_t codepoint, std::string &out) {
  if (codepoint <= 0x7FU) {
    out.push_back(static_cast<char>(codepoint));
  } else if (codepoint <= 0x7FFU) {
    out.push_back(static_cast<char>(0xC0U | (codepoint >> 6U)));
    out.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
  } else if (codepoint <= 0xFFFFU) {
    out.push_back(static_cast<char>(0xE0U | (codepoint >> 12U)));
    out.push_back(static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU)));
    out.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
  } else if (codepoint <= 0x10FFFFU) {
    out.push_back(static_cast<char>(0xF0U | (codepoint >> 18U)));
    out.push_back(static_cast<char>(0x80U | ((codepoint >> 12U) & 0x3FU)));
    out.push_back(static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU)));
    out.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
  } else {
    return false;
  }
  return true;
}

bool parse_hex4(const std::string &json, std::size_t &pos, uint32_t &value) {
  if (pos + 4U > json.size())
    return false;
  value = 0;
  for (std::size_t i = 0; i < 4U; ++i) {
    const int nibble = hex_value(json[pos++]);
    if (nibble < 0)
      return false;
    value = (value << 4U) | static_cast<uint32_t>(nibble);
  }
  return true;
}

std::vector<uint8_t> from_hex(const std::string &text) {
  std::string compact;
  compact.reserve(text.size());
  for (const unsigned char ch : text) {
    if (std::isxdigit(ch)) {
      compact.push_back(static_cast<char>(ch));
    } else if (!std::isspace(ch)) {
      return {};
    }
  }
  if (compact.empty() || compact.size() % 2U != 0U) {
    return {};
  }

  std::vector<uint8_t> out(compact.size() / 2U);
  for (std::size_t i = 0; i < out.size(); ++i) {
    const int hi = hex_value(compact[i * 2U]);
    const int lo = hex_value(compact[i * 2U + 1U]);
    if (hi < 0 || lo < 0) {
      return {};
    }
    out[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  return out;
}

std::string to_hex(const std::vector<uint8_t> &bytes) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2U);
  for (const uint8_t byte : bytes) {
    out.push_back(kHex[(byte >> 4) & 0x0fU]);
    out.push_back(kHex[byte & 0x0fU]);
  }
  return out;
}

std::string trim(const std::string &text) {
  std::size_t first = 0;
  while (first < text.size() &&
         std::isspace(static_cast<unsigned char>(text[first]))) {
    ++first;
  }
  std::size_t last = text.size();
  while (last > first &&
         std::isspace(static_cast<unsigned char>(text[last - 1U]))) {
    --last;
  }
  return text.substr(first, last - first);
}

bool parse_json_object(const std::string &json,
                       std::map<std::string, std::string> &fields) {
  fields.clear();
  std::size_t pos = 0;
  auto skip_ws = [&] {
    while (pos < json.size() &&
           std::isspace(static_cast<unsigned char>(json[pos]))) {
      ++pos;
    }
  };
  auto parse_string = [&](std::string &value) {
    skip_ws();
    if (pos >= json.size() || json[pos] != '"') {
      return false;
    }
    ++pos;
    value.clear();
    while (pos < json.size()) {
      const char ch = json[pos++];
      if (ch == '"') {
        return true;
      }
      if (ch == '\\') {
        if (pos >= json.size()) {
          return false;
        }
        const char escaped = json[pos++];
        switch (escaped) {
        case '"':
        case '\\':
        case '/':
          value.push_back(escaped);
          break;
        case 'b':
          value.push_back('\b');
          break;
        case 'f':
          value.push_back('\f');
          break;
        case 'n':
          value.push_back('\n');
          break;
        case 'r':
          value.push_back('\r');
          break;
	        case 't':
	          value.push_back('\t');
	          break;
	        case 'u': {
	          uint32_t codepoint = 0;
	          if (!parse_hex4(json, pos, codepoint)) {
	            return false;
	          }
	          if (codepoint >= 0xD800U && codepoint <= 0xDBFFU) {
	            if (pos + 2U > json.size() || json[pos++] != '\\' ||
	                json[pos++] != 'u') {
	              return false;
	            }
	            uint32_t low = 0;
	            if (!parse_hex4(json, pos, low) || low < 0xDC00U ||
	                low > 0xDFFFU) {
	              return false;
	            }
	            codepoint = 0x10000U + (((codepoint - 0xD800U) << 10U) |
	                                     (low - 0xDC00U));
	          } else if (codepoint >= 0xDC00U && codepoint <= 0xDFFFU) {
	            return false;
	          }
	          if (!append_utf8(codepoint, value)) {
	            return false;
	          }
	          break;
	        }
	        default:
	          return false;
	        }
      } else {
        value.push_back(ch);
      }
    }
    return false;
  };

  skip_ws();
  if (pos >= json.size() || json[pos++] != '{') {
    return false;
  }
  skip_ws();
  if (pos < json.size() && json[pos] == '}') {
    ++pos;
    skip_ws();
    return pos == json.size();
  }

  while (pos < json.size()) {
    std::string key;
    std::string value;
    if (!parse_string(key)) {
      return false;
    }
    skip_ws();
    if (pos >= json.size() || json[pos++] != ':') {
      return false;
    }
    if (!parse_string(value)) {
      return false;
    }
    fields[key] = value;
    skip_ws();
    if (pos < json.size() && json[pos] == ',') {
      ++pos;
      continue;
    }
    if (pos < json.size() && json[pos] == '}') {
      ++pos;
      skip_ws();
      return pos == json.size();
    }
    return false;
  }
  return false;
}

bool load_hex_file(const char *path, std::vector<uint8_t> &bytes) {
  std::ifstream input(path);
  if (!input) {
    return false;
  }
  std::string contents((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
  bytes = from_hex(contents);
  return !bytes.empty();
}

bool public_key_is_authorized(const std::vector<uint8_t> &public_key) {
  const char *path =
      env_or_default("TSH_AUTHORIZED_KEYS", "/etc/tsh/authorized_keys");
  std::ifstream input(path);
  if (!input) {
    return false;
  }

  std::string line;
  while (std::getline(input, line)) {
    const std::string candidate_text = trim(line);
    if (candidate_text.empty() || candidate_text[0] == '#') {
      continue;
    }
    if (from_hex(candidate_text) == public_key) {
      return true;
    }
  }
  return false;
}

bool derive_public_key(const std::vector<uint8_t> &private_key,
                       std::vector<uint8_t> &public_key) {
  if (private_key.size() == kEd25519PrivateKeyExpandedSize) {
    public_key.assign(private_key.begin() + kEd25519PrivateKeySeedSize,
                      private_key.end());
    return public_key.size() == kEd25519PublicKeySize;
  }
  if (private_key.size() != kEd25519PrivateKeySeedSize) {
    return false;
  }

  EVP_PKEY *key = EVP_PKEY_new_raw_private_key(
      EVP_PKEY_ED25519, nullptr, private_key.data(), private_key.size());
  if (!key) {
    return false;
  }

  public_key.assign(kEd25519PublicKeySize, 0);
  std::size_t public_len = public_key.size();
  const bool ok = EVP_PKEY_get_raw_public_key(key, public_key.data(),
                                              &public_len) == 1 &&
                  public_len == kEd25519PublicKeySize;
  EVP_PKEY_free(key);
  if (!ok) {
    public_key.clear();
  }
  return ok;
}

bool ssl_write_all(SSL *ssl, const uint8_t *data, uint32_t length) {
  uint32_t total = 0;
  while (total < length) {
    const int written = SSL_write(ssl, data + total,
                                  static_cast<int>(length - total));
    if (written > 0) {
      total += static_cast<uint32_t>(written);
      continue;
    }
	    const int error = SSL_get_error(ssl, written);
	    if (error == SSL_ERROR_WANT_WRITE || error == SSL_ERROR_WANT_READ) {
	      pollfd fd{};
	      fd.fd = SSL_get_fd(ssl);
	      fd.events = error == SSL_ERROR_WANT_WRITE ? POLLOUT : POLLIN;
	      if (fd.fd >= 0) {
	        while (::poll(&fd, 1, 30000) < 0 && errno == EINTR) {
	        }
	        if (fd.revents & (fd.events | POLLERR | POLLHUP | POLLNVAL))
	          continue;
	      }
	    }
	    return false;
	  }
  return true;
}

bool ssl_read_all(SSL *ssl, uint8_t *data, uint32_t length) {
  uint32_t total = 0;
  while (total < length) {
    const int received =
        SSL_read(ssl, data + total, static_cast<int>(length - total));
    if (received > 0) {
      total += static_cast<uint32_t>(received);
      continue;
    }
	    const int error = SSL_get_error(ssl, received);
	    if (error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE) {
	      pollfd fd{};
	      fd.fd = SSL_get_fd(ssl);
	      fd.events = error == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT;
	      if (fd.fd >= 0) {
	        while (::poll(&fd, 1, 30000) < 0 && errno == EINTR) {
	        }
	        if (fd.revents & (fd.events | POLLERR | POLLHUP | POLLNVAL))
	          continue;
	      }
	    }
	    return false;
	  }
  return true;
}

} // namespace

namespace tsh {

SecureChannel::SecureChannel()
    : transport_(nullptr), ctx_(nullptr), ssl_(nullptr), peer_identity_() {}

SecureChannel::SecureChannel(std::unique_ptr<ITransport> transport)
    : transport_(std::move(transport)), ctx_(nullptr), ssl_(nullptr),
      peer_identity_() {}

SecureChannel::~SecureChannel() { free_ssl_objects(ssl_, ctx_); }

bool SecureChannel::handshake(Mode mode) {
  OPENSSL_init_ssl(0, nullptr);
  free_ssl_objects(ssl_, ctx_);

  if (!transport_ || transport_->raw_fd() < 0) {
    return false;
  }

  if (mode == Mode::SERVER) {
    const char *cert_path =
        env_or_default("TSH_TLS_CERT", "/etc/tsh/server.crt");
    const char *key_path = env_or_default("TSH_TLS_KEY", "/etc/tsh/server.key");

    ctx_ = SSL_CTX_new(TLS_server_method());
    if (!ctx_) {
      return false;
    }
    if (SSL_CTX_set_min_proto_version(ctx_, TLS1_2_VERSION) != 1) {
      return false;
    }
    if (!load_certificate_and_key(ctx_, cert_path, key_path)) {
      return false;
    }
    if (!trust_certificate_path(ctx_, cert_path)) {
      return false;
    }
    SSL_CTX_set_verify(ctx_, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
                       nullptr);

    ssl_ = SSL_new(ctx_);
    if (!ssl_ || SSL_set_fd(ssl_, transport_->raw_fd()) != 1) {
      return false;
    }
    if (SSL_accept(ssl_) != 1) {
      return false;
    }
    if (!perform_nonce_handshake(mode)) {
      SSL_shutdown(ssl_);
      return false;
    }
    return true;
  }

  const char *client_cert_path =
      env_or_default("TSH_CLIENT_CERT", "/etc/tsh/client.crt");
  const char *client_key_path =
      env_or_default("TSH_CLIENT_KEY", "/etc/tsh/client.key");
  const char *server_cert_path =
      env_or_default("TSH_TLS_CERT", "/etc/tsh/server.crt");

  ctx_ = SSL_CTX_new(TLS_client_method());
  if (!ctx_) {
    return false;
  }
  if (SSL_CTX_set_min_proto_version(ctx_, TLS1_2_VERSION) != 1) {
    return false;
  }
  if (!load_certificate_and_key(ctx_, client_cert_path, client_key_path)) {
    return false;
  }
  if (!trust_certificate_path(ctx_, server_cert_path)) {
    return false;
  }
  SSL_CTX_set_verify(ctx_, SSL_VERIFY_PEER, nullptr);

  ssl_ = SSL_new(ctx_);
  if (!ssl_ || SSL_set_fd(ssl_, transport_->raw_fd()) != 1) {
    return false;
  }
  if (SSL_connect(ssl_) != 1) {
    return false;
  }
  if (!perform_nonce_handshake(mode)) {
    SSL_shutdown(ssl_);
    return false;
  }
  return true;
}

bool SecureChannel::perform_nonce_handshake(Mode mode) {
  if (mode == Mode::SERVER) {
    std::vector<uint8_t> frame;
    MsgType type = MsgType::COMMAND;
    std::string reject_reason = "malformed";
    bool accepted = false;

    if (receive_message(frame, type) && type == MsgType::COMMAND) {
      const std::string json(frame.begin(), frame.end());
      std::map<std::string, std::string> fields;
      if (parse_json_object(json, fields)) {
        const auto nonce_it = fields.find("nonce");
        const auto sig_it = fields.find("sig");
        const auto pub_it = fields.find("pub");
        if (nonce_it == fields.end() || sig_it == fields.end() ||
            pub_it == fields.end()) {
          reject_reason = "missing field";
        } else {
          const std::vector<uint8_t> signature = from_hex(sig_it->second);
          const std::vector<uint8_t> public_key = from_hex(pub_it->second);
	          if (!NonceGate::verify_nonce(nonce_it->second, signature,
	                                       public_key)) {
	            reject_reason = "invalid signature";
	          } else if (!public_key_is_authorized(public_key)) {
	            reject_reason = "unauthorized public key";
	          } else {
	            const auto nonce_result =
	                g_server_nonce_gate.check_and_record_with_reason(
	                    nonce_it->second);
	            if (nonce_result ==
	                tsh::NonceGate::CheckResult::InvalidOrExpired) {
	              reject_reason = "invalid or expired nonce";
	            } else if (nonce_result ==
	                       tsh::NonceGate::CheckResult::Replayed) {
	              reject_reason = "replayed nonce";
	            } else if (nonce_result ==
	                       tsh::NonceGate::CheckResult::CacheFull) {
	              reject_reason = "nonce cache full";
	            } else {
	              accepted = true;
	              g_server_nonce_gate.prune_expired();
	            }
	          }
        }
      }
    }

    const std::string response =
        accepted ? "{\"status\":\"ok\"}"
                 : "{\"status\":\"rejected\",\"reason\":\"" + reject_reason +
                       "\"}";
    const std::vector<uint8_t> response_bytes(response.begin(), response.end());
    if (!send_message(response_bytes, MsgType::COMMAND)) {
      return false;
    }
    return accepted;
  }

  const char *key_path = env_or_default("TSH_CLIENT_ED25519_KEY",
                                        "/etc/tsh/client_ed25519.key");
  if (!load_hex_file(key_path, local_private_key_) ||
      !derive_public_key(local_private_key_, local_public_key_)) {
    return false;
  }

  const std::string nonce = NonceGate::generate_nonce();
  const std::vector<uint8_t> signature =
      NonceGate::sign_nonce(nonce, local_private_key_);
  if (nonce.empty() || signature.empty()) {
    return false;
  }

  const std::string frame =
      "{\"nonce\":\"" + nonce + "\",\"sig\":\"" + to_hex(signature) +
      "\",\"pub\":\"" + to_hex(local_public_key_) + "\"}";
  const std::vector<uint8_t> frame_bytes(frame.begin(), frame.end());
  if (!send_message(frame_bytes, MsgType::COMMAND)) {
    return false;
  }

  std::vector<uint8_t> response;
  MsgType response_type = MsgType::COMMAND;
  if (!receive_message(response, response_type) ||
      response_type != MsgType::COMMAND) {
    return false;
  }
  const std::string response_json(response.begin(), response.end());
  std::map<std::string, std::string> fields;
  if (!parse_json_object(response_json, fields)) {
    return false;
  }
  const auto status = fields.find("status");
  return status != fields.end() && status->second == "ok";
}

bool SecureChannel::send_message(const std::vector<uint8_t> &message,
                                 MsgType type) {
  if (!ssl_ || message.size() > kMaxFrameLength) {
    return false;
  }

  const uint32_t length = static_cast<uint32_t>(message.size());
  const std::array<uint8_t, 5> header = {
      {static_cast<uint8_t>(type), static_cast<uint8_t>((length >> 24) & 0xff),
       static_cast<uint8_t>((length >> 16) & 0xff),
       static_cast<uint8_t>((length >> 8) & 0xff),
       static_cast<uint8_t>(length & 0xff)}};

  return ssl_write_all(ssl_, header.data(), static_cast<uint32_t>(header.size())) &&
         ssl_write_all(ssl_, message.data(), length);
}

bool SecureChannel::receive_message(std::vector<uint8_t> &message,
                                    MsgType &type) {
  if (!ssl_) {
    return false;
  }

  std::array<uint8_t, 5> header = {};
  if (!ssl_read_all(ssl_, header.data(), static_cast<uint32_t>(header.size()))) {
    return false;
  }

  const uint32_t length = (static_cast<uint32_t>(header[1]) << 24) |
                          (static_cast<uint32_t>(header[2]) << 16) |
                          (static_cast<uint32_t>(header[3]) << 8) |
                          static_cast<uint32_t>(header[4]);
  if (length > kMaxFrameLength) {
    return false;
  }

  std::vector<uint8_t> payload(length);
  if (!ssl_read_all(ssl_, payload.data(), length)) {
    return false;
  }

  type = static_cast<MsgType>(header[0]);
  message = std::move(payload);
  return true;
}

void SecureChannel::set_peer_identity(const std::string &identity) {
  peer_identity_ = identity;
}

int SecureChannel::raw_fd() const {
  return transport_ ? transport_->raw_fd() : -1;
}

} // namespace tsh
