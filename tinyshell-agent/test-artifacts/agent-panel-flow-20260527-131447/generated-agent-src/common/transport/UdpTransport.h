#pragma once

#include "ITransport.h"

#include <cerrno>
#include <cstring>
#include <iostream>
#include <sys/socket.h>
#include <type_traits>
#include <unistd.h>

namespace tsh {

// Thread safety: callers must externally synchronize access when sharing one
// UdpTransport instance across threads.
class UdpTransport : public ITransport {
public:
  explicit UdpTransport(int fd) : fd_(fd) {}

  ~UdpTransport() override {
    if (fd_ != -1) {
      // close() errors are intentionally ignored during destruction.
      (void)::close(fd_);
      fd_ = -1;
    }
  }

  UdpTransport(const UdpTransport &) = delete;
  UdpTransport &operator=(const UdpTransport &) = delete;

  UdpTransport(UdpTransport &&other) noexcept : fd_(other.fd_) {
    other.fd_ = -1;
  }

  UdpTransport &operator=(UdpTransport &&other) noexcept {
    if (this != &other) {
      if (fd_ != -1) {
        // close() errors are intentionally ignored while replacing ownership.
        (void)::close(fd_);
      }
      fd_ = other.fd_;
      other.fd_ = -1;
    }
    return *this;
  }

  bool send(const void *buffer, size_t length) override {
    if (length > kMaxUdpPayload) {
      log_error("send payload too large", EMSGSIZE);
      return false;
    }

    ssize_t written = ::send(fd_, buffer, length, MSG_NOSIGNAL);
    if (written < 0 && errno == EINTR) {
      written = ::send(fd_, buffer, length, MSG_NOSIGNAL);
    }
    if (written < 0) {
      log_error("send failed", errno);
      return false;
    }
    if (static_cast<size_t>(written) != length) {
      log_error("send wrote partial datagram", EIO);
      return false;
    }
    return true;
  }

  bool recv(void *buffer, size_t length) override {
    ssize_t received = ::recv(fd_, buffer, length, 0);
    if (received < 0 && errno == EINTR) {
      received = ::recv(fd_, buffer, length, 0);
    }
    if (received < 0) {
      log_error("recv failed", errno);
      return false;
    }
    if (received == 0) {
      log_error("recv returned EOF", ECONNRESET);
      return false;
    }
    return true;
  }

  int raw_fd() const override { return fd_; }

private:
  static constexpr size_t kMaxUdpPayload = 65507;

  static void log_error(const char *operation, int err) {
    std::cerr << "[UdpTransport] " << operation << ": " << std::strerror(err)
              << "\n";
  }

  int fd_;
};

static_assert(std::is_move_constructible_v<tsh::UdpTransport>,
              "UdpTransport must be move constructible");
static_assert(!std::is_copy_constructible_v<tsh::UdpTransport>,
              "UdpTransport must not be copy constructible");

} // namespace tsh

using UdpTransport = tsh::UdpTransport;
