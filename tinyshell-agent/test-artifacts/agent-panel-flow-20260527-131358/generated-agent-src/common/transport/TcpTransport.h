#pragma once

#include "ITransport.h"

#include <cerrno>
#include <cstdint>
#include <sys/socket.h>
#include <unistd.h>

namespace tsh {

class TcpTransport : public ITransport {
public:
  explicit TcpTransport(int fd) : fd_(fd) {}

  ~TcpTransport() override {
    if (fd_ != -1) {
      ::close(fd_);
      fd_ = -1;
    }
  }

  TcpTransport(const TcpTransport &) = delete;
  TcpTransport &operator=(const TcpTransport &) = delete;

  TcpTransport(TcpTransport &&other) noexcept : fd_(other.fd_) {
    other.fd_ = -1;
  }

  TcpTransport &operator=(TcpTransport &&other) noexcept {
    if (this != &other) {
      if (fd_ != -1)
        ::close(fd_);
      fd_ = other.fd_;
      other.fd_ = -1;
    }
    return *this;
  }

  bool send(const void *buffer, size_t length) override {
    const auto *data = static_cast<const uint8_t *>(buffer);
    size_t total = 0;
    while (total < length) {
      const ssize_t written =
          ::send(fd_, data + total, length - total, MSG_NOSIGNAL);
      if (written < 0 && errno == EINTR) {
        continue;
      }
      if (written <= 0) {
        return false;
      }
      total += static_cast<size_t>(written);
    }
    return true;
  }

  bool recv(void *buffer, size_t length) override {
    auto *data = static_cast<uint8_t *>(buffer);
    size_t total = 0;
    while (total < length) {
      const ssize_t received = ::recv(fd_, data + total, length - total, 0);
      if (received < 0 && errno == EINTR) {
        continue;
      }
      if (received <= 0) {
        return false;
      }
      total += static_cast<size_t>(received);
    }
    return true;
  }

  int raw_fd() const override { return fd_; }

private:
  int fd_;
};

} // namespace tsh

using TcpTransport = tsh::TcpTransport;
