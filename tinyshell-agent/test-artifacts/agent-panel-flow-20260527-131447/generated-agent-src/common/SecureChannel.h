#pragma once

#include "NonceGate.h"
#include "transport/ITransport.h"

#include <cstdint>
#include <memory>
#include <openssl/ssl.h>
#include <string>
#include <vector>

namespace tsh {

class SecureChannel {
public:
  explicit SecureChannel(std::unique_ptr<ITransport> transport);
  enum class Mode { CLIENT, SERVER };
  enum class MsgType : uint8_t {
    COMMAND = 1,
    PTY_INPUT = 2,
    PTY_OUTPUT = 3,
    PTY_EXIT = 4
  };
  bool handshake(Mode mode);
  virtual bool send_message(const std::vector<uint8_t> &message, MsgType type);
  virtual bool receive_message(std::vector<uint8_t> &message, MsgType &type);
  void set_peer_identity(const std::string &identity);
  virtual int raw_fd() const;
  virtual ~SecureChannel();

protected:
  SecureChannel();

private:
  bool perform_nonce_handshake(Mode mode);

  std::unique_ptr<ITransport> transport_;
  SSL_CTX *ctx_;
  SSL *ssl_;
  std::string peer_identity_;
  std::vector<uint8_t> local_private_key_;
  std::vector<uint8_t> local_public_key_;
};

} // namespace tsh

using SecureChannel = tsh::SecureChannel;
