#include "common/SecureChannel.h"
#include "server/RootShell.h"
#include "server/StructuredAuditLogger.h"

#include <cstdio>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

class MockSecureChannel : public tsh::SecureChannel {
public:
  struct Message {
    std::vector<uint8_t> payload;
    MsgType type;
  };

  MockSecureChannel() {
    if (pipe(signal_fds_) != 0) {
      throw std::runtime_error("pipe failed");
    }
  }

  ~MockSecureChannel() override {
    ::close(signal_fds_[0]);
    ::close(signal_fds_[1]);
  }

  int raw_fd() const override { return signal_fds_[0]; }

  bool send_message(const std::vector<uint8_t> &message, MsgType type) override {
    std::lock_guard<std::mutex> lock(mutex_);
    outgoing_.push({message, type});
    return true;
  }

  bool receive_message(std::vector<uint8_t> &message, MsgType &type) override {
    char byte = 0;
    if (::read(signal_fds_[0], &byte, 1) != 1) {
      return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (incoming_.empty()) {
      return false;
    }
    const Message next = incoming_.front();
    incoming_.pop();
    message = next.payload;
    type = next.type;
    return true;
  }

  void queue_incoming(std::vector<uint8_t> payload, MsgType type) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      incoming_.push({std::move(payload), type});
    }
    const char byte = 'x';
    if (::write(signal_fds_[1], &byte, 1) != 1) {
      throw std::runtime_error("signal write failed");
    }
  }

private:
  int signal_fds_[2]{-1, -1};
  mutable std::mutex mutex_;
  std::queue<Message> incoming_;
  std::queue<Message> outgoing_;
};

std::filesystem::path temp_log_path() {
  return std::filesystem::temp_directory_path() /
         ("tsh-root-shell-test-" +
          std::to_string(static_cast<long long>(getpid())) + ".log");
}

} // namespace

int main() {
#ifndef __linux__
  std::cout << "PASS skipped_non_linux\n";
  return 0;
#else
  const auto log_path = temp_log_path();
  std::filesystem::remove(log_path);
  tsh::StructuredAuditLogger audit(log_path.string());
  MockSecureChannel sc;
  sc.queue_incoming(std::vector<uint8_t>{}, tsh::SecureChannel::MsgType::PTY_EXIT);

  const std::string result = tsh::RootShell::run(sc, audit, "test-controller");
  const auto records = audit.read_recent(20);
  std::filesystem::remove(log_path);

  bool saw_start = false;
  bool saw_end = false;
  for (const auto &record : records) {
    saw_start = saw_start || record.find("rootshell_start") != std::string::npos;
    saw_end = saw_end || record.find("rootshell_end") != std::string::npos;
  }

  if (!result.empty() || !saw_start || !saw_end) {
    std::cerr << "FAIL root shell immediate exit\n";
    return 1;
  }
  std::cout << "PASS test_root_shell\n";
  return 0;
#endif
}
