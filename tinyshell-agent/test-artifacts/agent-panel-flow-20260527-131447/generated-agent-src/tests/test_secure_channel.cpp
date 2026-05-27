#include "common/SecureChannel.h"
#include "common/NonceGate.h"
#include "common/transport/TcpTransport.h"

#include <array>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <openssl/evp.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

constexpr uint32_t kMaxFrameLength = 1024U * 1024U;

struct CertPair {
  std::filesystem::path cert_path;
  std::filesystem::path key_path;
};

struct Ed25519KeyPair {
  std::vector<uint8_t> private_key;
  std::vector<uint8_t> public_key;
};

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

bool add_extension(X509 *cert, int nid, const char *value) {
  X509V3_CTX ctx;
  X509V3_set_ctx(&ctx, cert, cert, nullptr, nullptr, 0);
  X509_EXTENSION *ext = X509V3_EXT_conf_nid(nullptr, &ctx, nid, value);
  if (!ext) {
    return false;
  }
  const int ok = X509_add_ext(cert, ext, -1);
  X509_EXTENSION_free(ext);
  return ok == 1;
}

EVP_PKEY *generate_key() {
  EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr);
  if (!ctx) {
    return nullptr;
  }

  EVP_PKEY *key = nullptr;
  if (EVP_PKEY_keygen_init(ctx) != 1 ||
      EVP_PKEY_CTX_set_rsa_keygen_bits(ctx, 2048) != 1 ||
      EVP_PKEY_keygen(ctx, &key) != 1) {
    EVP_PKEY_free(key);
    key = nullptr;
  }

  EVP_PKEY_CTX_free(ctx);
  return key;
}

X509 *generate_certificate(EVP_PKEY *key, int serial, const std::string &name) {
  X509 *cert = X509_new();
  if (!cert) {
    return nullptr;
  }

  X509_set_version(cert, 2);
  ASN1_INTEGER_set(X509_get_serialNumber(cert), serial);
  X509_gmtime_adj(X509_getm_notBefore(cert), -60);
  X509_gmtime_adj(X509_getm_notAfter(cert), 3600);
  X509_set_pubkey(cert, key);

  X509_NAME *subject = X509_get_subject_name(cert);
  X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC,
                             reinterpret_cast<const unsigned char *>(name.c_str()),
                             -1, -1, 0);
  X509_set_issuer_name(cert, subject);

  if (!add_extension(cert, NID_basic_constraints, "critical,CA:TRUE") ||
      !add_extension(cert, NID_key_usage,
                     "critical,digitalSignature,keyEncipherment,keyCertSign") ||
      !add_extension(cert, NID_ext_key_usage, "serverAuth,clientAuth") ||
      X509_sign(cert, key, EVP_sha256()) == 0) {
    X509_free(cert);
    return nullptr;
  }

  return cert;
}

bool write_cert_pair(const CertPair &files, X509 *cert, EVP_PKEY *key) {
  FILE *cert_file = std::fopen(files.cert_path.c_str(), "w");
  if (!cert_file) {
    return false;
  }
  const bool cert_ok = PEM_write_X509(cert_file, cert) == 1;
  std::fclose(cert_file);

  FILE *key_file = std::fopen(files.key_path.c_str(), "w");
  if (!key_file) {
    return false;
  }
  const bool key_ok = PEM_write_PrivateKey(key_file, key, nullptr, nullptr, 0,
                                           nullptr, nullptr) == 1;
  std::fclose(key_file);

  return cert_ok && key_ok;
}

bool generate_cert_pair(const CertPair &files, int serial,
                        const std::string &name) {
  EVP_PKEY *key = generate_key();
  if (!key) {
    return false;
  }

  X509 *cert = generate_certificate(key, serial, name);
  const bool ok = cert && write_cert_pair(files, cert, key);

  X509_free(cert);
  EVP_PKEY_free(key);
  return ok;
}

bool generate_ed25519_keypair(Ed25519KeyPair &keys) {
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

  std::vector<uint8_t> private_seed(32);
  keys.public_key.assign(32, 0);
  std::size_t private_len = private_seed.size();
  std::size_t public_len = keys.public_key.size();
  const bool ok =
      EVP_PKEY_get_raw_private_key(key, private_seed.data(), &private_len) ==
          1 &&
      EVP_PKEY_get_raw_public_key(key, keys.public_key.data(), &public_len) ==
          1 &&
      private_len == private_seed.size() &&
      public_len == keys.public_key.size();

  EVP_PKEY_free(key);
  if (!ok) {
    return false;
  }

  keys.private_key = private_seed;
  keys.private_key.insert(keys.private_key.end(), keys.public_key.begin(),
                          keys.public_key.end());
  return true;
}

bool write_text_file(const std::filesystem::path &path,
                     const std::string &contents) {
  std::ofstream output(path);
  if (!output) {
    return false;
  }
  output << contents;
  return static_cast<bool>(output);
}

void configure_tls_paths(const CertPair &trusted, const CertPair &client) {
  setenv("TSH_TLS_CERT", trusted.cert_path.c_str(), 1);
  setenv("TSH_TLS_KEY", trusted.key_path.c_str(), 1);
  setenv("TSH_CLIENT_CERT", client.cert_path.c_str(), 1);
  setenv("TSH_CLIENT_KEY", client.key_path.c_str(), 1);
}

void configure_nonce_paths(const std::filesystem::path &authorized_keys,
                           const std::filesystem::path &client_key) {
  setenv("TSH_AUTHORIZED_KEYS", authorized_keys.c_str(), 1);
  setenv("TSH_CLIENT_ED25519_KEY", client_key.c_str(), 1);
}

bool make_channels(std::unique_ptr<tsh::SecureChannel> &server,
                   std::unique_ptr<tsh::SecureChannel> &client) {
  int fds[2] = {-1, -1};
  if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
    return false;
  }

  server = std::make_unique<tsh::SecureChannel>(
      std::make_unique<tsh::TcpTransport>(fds[0]));
  client = std::make_unique<tsh::SecureChannel>(
      std::make_unique<tsh::TcpTransport>(fds[1]));
  return true;
}

bool make_server_channel(std::unique_ptr<tsh::SecureChannel> &server,
                         int &client_fd) {
  int fds[2] = {-1, -1};
  if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
    return false;
  }

  server = std::make_unique<tsh::SecureChannel>(
      std::make_unique<tsh::TcpTransport>(fds[0]));
  client_fd = fds[1];
  return true;
}

bool complete_handshake(tsh::SecureChannel &server, tsh::SecureChannel &client,
                        bool &server_ok, bool &client_ok) {
  std::thread server_thread([&] {
    server_ok = server.handshake(tsh::SecureChannel::Mode::SERVER);
  });
  std::thread client_thread([&] {
    client_ok = client.handshake(tsh::SecureChannel::Mode::CLIENT);
  });

  server_thread.join();
  client_thread.join();
  return server_ok && client_ok;
}

bool ssl_write_all(SSL *ssl, const uint8_t *data, uint32_t length) {
  uint32_t total = 0;
  while (total < length) {
    const int written =
        SSL_write(ssl, data + total, static_cast<int>(length - total));
    if (written > 0) {
      total += static_cast<uint32_t>(written);
      continue;
    }
    if (SSL_get_error(ssl, written) == SSL_ERROR_WANT_WRITE) {
      continue;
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
    if (SSL_get_error(ssl, received) == SSL_ERROR_WANT_READ) {
      continue;
    }
    return false;
  }
  return true;
}

bool send_manual_message(SSL *ssl, const std::vector<uint8_t> &payload,
                         tsh::SecureChannel::MsgType type) {
  if (payload.size() > kMaxFrameLength) {
    return false;
  }
  const uint32_t length = static_cast<uint32_t>(payload.size());
  const std::array<uint8_t, 5> header = {
      {static_cast<uint8_t>(type), static_cast<uint8_t>((length >> 24) & 0xff),
       static_cast<uint8_t>((length >> 16) & 0xff),
       static_cast<uint8_t>((length >> 8) & 0xff),
       static_cast<uint8_t>(length & 0xff)}};
  return ssl_write_all(ssl, header.data(), static_cast<uint32_t>(header.size())) &&
         ssl_write_all(ssl, payload.data(), length);
}

bool receive_manual_message(SSL *ssl, std::string &payload,
                            tsh::SecureChannel::MsgType &type) {
  std::array<uint8_t, 5> header = {};
  if (!ssl_read_all(ssl, header.data(), static_cast<uint32_t>(header.size()))) {
    return false;
  }
  const uint32_t length = (static_cast<uint32_t>(header[1]) << 24) |
                          (static_cast<uint32_t>(header[2]) << 16) |
                          (static_cast<uint32_t>(header[3]) << 8) |
                          static_cast<uint32_t>(header[4]);
  if (length > kMaxFrameLength) {
    return false;
  }
  std::vector<uint8_t> data(length);
  if (!ssl_read_all(ssl, data.data(), length)) {
    return false;
  }
  type = static_cast<tsh::SecureChannel::MsgType>(header[0]);
  payload.assign(data.begin(), data.end());
  return true;
}

bool manual_nonce_client(int fd, const CertPair &trusted,
                         const std::string &nonce_frame_json,
                         bool expect_ok) {
  SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
  if (!ctx) {
    ::close(fd);
    return false;
  }

  bool ok = SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) == 1 &&
            SSL_CTX_use_certificate_file(ctx, trusted.cert_path.c_str(),
                                         SSL_FILETYPE_PEM) == 1 &&
            SSL_CTX_use_PrivateKey_file(ctx, trusted.key_path.c_str(),
                                        SSL_FILETYPE_PEM) == 1 &&
            SSL_CTX_load_verify_locations(ctx, trusted.cert_path.c_str(),
                                          nullptr) == 1;
  SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);

  SSL *ssl = ok ? SSL_new(ctx) : nullptr;
  ok = ok && ssl && SSL_set_fd(ssl, fd) == 1 && SSL_connect(ssl) == 1;
  const std::vector<uint8_t> frame(nonce_frame_json.begin(),
                                   nonce_frame_json.end());
  ok = ok &&
       send_manual_message(ssl, frame, tsh::SecureChannel::MsgType::COMMAND);

  std::string response;
  tsh::SecureChannel::MsgType response_type = tsh::SecureChannel::MsgType::COMMAND;
  ok = ok && receive_manual_message(ssl, response, response_type) &&
       response_type == tsh::SecureChannel::MsgType::COMMAND;
  const bool got_ok = response.find("\"status\":\"ok\"") != std::string::npos;

  if (ssl) {
    SSL_shutdown(ssl);
    SSL_free(ssl);
  }
  SSL_CTX_free(ctx);
  ::close(fd);
  return ok && got_ok == expect_ok;
}

std::string make_nonce_frame(const Ed25519KeyPair &keys,
                             const std::string &nonce, bool tamper_signature) {
  std::vector<uint8_t> signature = tsh::NonceGate::sign_nonce(nonce, keys.private_key);
  if (tamper_signature && !signature.empty()) {
    signature[0] ^= 0x01U;
  }
  return "{\"nonce\":\"" + nonce + "\",\"sig\":\"" + to_hex(signature) +
         "\",\"pub\":\"" + to_hex(keys.public_key) + "\"}";
}

bool run_manual_nonce_connection(const CertPair &trusted,
                                 const std::string &nonce_frame_json,
                                 bool expect_client_ok,
                                 bool expect_server_ok) {
  std::unique_ptr<tsh::SecureChannel> server;
  int client_fd = -1;
  if (!make_server_channel(server, client_fd)) {
    return false;
  }

  bool server_ok = false;
  bool client_ok = false;
  std::thread server_thread([&] {
    server_ok = server->handshake(tsh::SecureChannel::Mode::SERVER);
  });
  std::thread client_thread([&] {
    client_ok = manual_nonce_client(client_fd, trusted, nonce_frame_json,
                                    expect_client_ok);
  });

  server_thread.join();
  client_thread.join();
  return client_ok && server_ok == expect_server_ok;
}

template <typename Callback>
bool with_handshaken_channels(Callback callback) {
  std::unique_ptr<tsh::SecureChannel> server;
  std::unique_ptr<tsh::SecureChannel> client;
  if (!make_channels(server, client)) {
    return false;
  }

  bool server_ok = false;
  bool client_ok = false;
  if (!complete_handshake(*server, *client, server_ok, client_ok)) {
    return false;
  }

  return callback(*server, *client);
}

std::vector<uint8_t> make_payload(std::size_t size) {
  std::vector<uint8_t> payload(size);
  for (std::size_t i = 0; i < payload.size(); ++i) {
    payload[i] = static_cast<uint8_t>((i * 31U) & 0xffU);
  }
  return payload;
}

bool send_and_receive(tsh::SecureChannel &sender, tsh::SecureChannel &receiver,
                      const std::vector<uint8_t> &payload,
                      tsh::SecureChannel::MsgType type) {
  bool send_ok = false;
  bool receive_ok = false;
  std::vector<uint8_t> received;
  tsh::SecureChannel::MsgType received_type = tsh::SecureChannel::MsgType::COMMAND;

  std::thread receive_thread([&] {
    receive_ok = receiver.receive_message(received, received_type);
  });
  std::thread send_thread(
      [&] { send_ok = sender.send_message(payload, type); });

  send_thread.join();
  receive_thread.join();

  return send_ok && receive_ok && received_type == type && received == payload;
}

bool test_handshake_success() {
  return with_handshaken_channels(
      [](tsh::SecureChannel &, tsh::SecureChannel &) { return true; });
}

bool test_full_handshake_valid_keypair() {
  return test_handshake_success();
}

bool test_unknown_public_key_fails(const std::filesystem::path &authorized_keys,
                                   const std::filesystem::path &unknown_key) {
  setenv("TSH_CLIENT_ED25519_KEY", unknown_key.c_str(), 1);
  setenv("TSH_AUTHORIZED_KEYS", authorized_keys.c_str(), 1);

  std::unique_ptr<tsh::SecureChannel> server;
  std::unique_ptr<tsh::SecureChannel> client;
  if (!make_channels(server, client)) {
    return false;
  }

  bool server_ok = false;
  bool client_ok = false;
  complete_handshake(*server, *client, server_ok, client_ok);
  return !server_ok && !client_ok;
}

bool test_replayed_nonce_frame_rejected(const CertPair &trusted,
                                        const Ed25519KeyPair &keys) {
  const std::string nonce = tsh::NonceGate::generate_nonce();
  const std::string frame = make_nonce_frame(keys, nonce, false);

  return run_manual_nonce_connection(trusted, frame, true, true) &&
         run_manual_nonce_connection(trusted, frame, false, false);
}

bool test_tampered_nonce_signature_rejected(const CertPair &trusted,
                                            const Ed25519KeyPair &keys) {
  const std::string frame =
      make_nonce_frame(keys, tsh::NonceGate::generate_nonce(), true);
  return run_manual_nonce_connection(trusted, frame, false, false);
}

bool test_all_message_types_round_trip() {
  return with_handshaken_channels([](tsh::SecureChannel &server,
                                     tsh::SecureChannel &client) {
    const std::array<tsh::SecureChannel::MsgType, 4> types = {
        {tsh::SecureChannel::MsgType::COMMAND,
         tsh::SecureChannel::MsgType::PTY_INPUT,
         tsh::SecureChannel::MsgType::PTY_OUTPUT,
         tsh::SecureChannel::MsgType::PTY_EXIT}};
    const std::vector<uint8_t> payload = {'t', 's', 'h'};

    for (const auto type : types) {
      if (!send_and_receive(client, server, payload, type)) {
        return false;
      }
    }
    return true;
  });
}

bool test_message_sizes_round_trip() {
  return with_handshaken_channels([](tsh::SecureChannel &server,
                                     tsh::SecureChannel &client) {
    const std::array<std::size_t, 4> sizes = {
        {1U, 1024U, 100U * 1024U, kMaxFrameLength}};
    for (const auto size : sizes) {
      const auto payload = make_payload(size);
      if (!send_and_receive(client, server, payload,
                            tsh::SecureChannel::MsgType::COMMAND)) {
        return false;
      }
    }
    return true;
  });
}

bool test_oversized_message_rejected() {
  return with_handshaken_channels([](tsh::SecureChannel &,
                                     tsh::SecureChannel &client) {
    const auto payload = make_payload(static_cast<std::size_t>(kMaxFrameLength) + 1U);
    return !client.send_message(payload, tsh::SecureChannel::MsgType::COMMAND);
  });
}

bool test_wrong_client_certificate_fails(const CertPair &trusted,
                                         const CertPair &wrong) {
  configure_tls_paths(trusted, wrong);

  std::unique_ptr<tsh::SecureChannel> server;
  std::unique_ptr<tsh::SecureChannel> client;
  if (!make_channels(server, client)) {
    return false;
  }

  bool server_ok = false;
  bool client_ok = false;
  complete_handshake(*server, *client, server_ok, client_ok);
  return !server_ok || !client_ok;
}

bool run_test(const std::string &name, bool result) {
  std::cout << (result ? "PASS" : "FAIL") << " " << name << '\n';
  return result;
}

} // namespace

int main() {
  const auto temp_dir =
      std::filesystem::temp_directory_path() /
      ("tsh-secure-channel-tests-" + std::to_string(static_cast<long long>(::getpid())));
  std::filesystem::remove_all(temp_dir);
  std::filesystem::create_directories(temp_dir);

  const CertPair trusted{temp_dir / "trusted.crt", temp_dir / "trusted.key"};
  const CertPair wrong{temp_dir / "wrong.crt", temp_dir / "wrong.key"};
  const auto authorized_keys_path = temp_dir / "authorized_keys";
  const auto client_ed25519_key_path = temp_dir / "client_ed25519.key";
  const auto unknown_ed25519_key_path = temp_dir / "unknown_ed25519.key";
  Ed25519KeyPair client_ed25519;
  Ed25519KeyPair unknown_ed25519;

  bool all_passed = true;
  all_passed &= run_test("generate_test_certificates",
                         generate_cert_pair(trusted, 1, "trusted") &&
                             generate_cert_pair(wrong, 2, "wrong"));
  all_passed &= run_test(
      "generate_ed25519_keypairs",
      generate_ed25519_keypair(client_ed25519) &&
          generate_ed25519_keypair(unknown_ed25519) &&
          write_text_file(authorized_keys_path,
                          to_hex(client_ed25519.public_key) + "\n") &&
          write_text_file(client_ed25519_key_path,
                          to_hex(client_ed25519.private_key) + "\n") &&
          write_text_file(unknown_ed25519_key_path,
                          to_hex(unknown_ed25519.private_key) + "\n"));

  configure_tls_paths(trusted, trusted);
  configure_nonce_paths(authorized_keys_path, client_ed25519_key_path);
  all_passed &= run_test("server_client_handshake_success", test_handshake_success());
  all_passed &= run_test("full_handshake_valid_keypair",
                         test_full_handshake_valid_keypair());
  all_passed &= run_test(
      "unknown_public_key_fails",
      test_unknown_public_key_fails(authorized_keys_path,
                                    unknown_ed25519_key_path));
  configure_nonce_paths(authorized_keys_path, client_ed25519_key_path);
  all_passed &= run_test(
      "replayed_nonce_frame_rejected",
      test_replayed_nonce_frame_rejected(trusted, client_ed25519));
  all_passed &= run_test(
      "tampered_nonce_signature_rejected",
      test_tampered_nonce_signature_rejected(trusted, client_ed25519));
  all_passed &= run_test("all_message_types_round_trip",
                         test_all_message_types_round_trip());
  all_passed &= run_test("message_sizes_round_trip", test_message_sizes_round_trip());
  all_passed &= run_test("oversized_message_rejected",
                         test_oversized_message_rejected());
  all_passed &= run_test("wrong_client_certificate_fails",
                         test_wrong_client_certificate_fails(trusted, wrong));

  std::filesystem::remove_all(temp_dir);
  return all_passed ? 0 : 1;
}
