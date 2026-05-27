#include "common/SecureChannel.h"
#include "server/PtySandbox.h"
#include "server/PtySession.h"
#include "server/StructuredAuditLogger.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <queue>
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
    close(signal_fds_[0]);
    close(signal_fds_[1]);
  }

  int raw_fd() const override { return signal_fds_[0]; }

  bool send_message(const std::vector<uint8_t> &message, MsgType type) override {
    std::lock_guard<std::mutex> lock(mutex_);
    outgoing_.push({message, type});
    return true;
  }

  bool receive_message(std::vector<uint8_t> &message, MsgType &type) override {
    char byte = 0;
    if (read(signal_fds_[0], &byte, 1) != 1) {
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

  void queue_incoming(const std::string &payload, MsgType type) {
    std::vector<uint8_t> bytes(payload.begin(), payload.end());
    queue_incoming(std::move(bytes), type);
  }

  void queue_incoming(std::vector<uint8_t> payload, MsgType type) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      incoming_.push({std::move(payload), type});
    }
    const char byte = 'x';
    const ssize_t written = write(signal_fds_[1], &byte, 1);
    if (written != 1) {
      throw std::runtime_error("signal write failed");
    }
  }

  std::vector<Message> outgoing() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::queue<Message> copy = outgoing_;
    std::vector<Message> result;
    while (!copy.empty()) {
      result.push_back(copy.front());
      copy.pop();
    }
    return result;
  }

private:
  int signal_fds_[2]{-1, -1};
  mutable std::mutex mutex_;
  std::queue<Message> incoming_;
  std::queue<Message> outgoing_;
};

std::filesystem::path temp_log_path(const std::string &name) {
  return std::filesystem::temp_directory_path() /
         ("tsh-pty-test-" + std::to_string(static_cast<long long>(getpid())) +
          "-" + name + ".log");
}

bool expect(bool condition, const std::string &message) {
  if (!condition) {
    std::cerr << "    " << message << '\n';
  }
  return condition;
}

bool test_sandbox_available_on_linux() {
#ifdef __linux__
  return expect(tsh::PtySandbox::is_available(), "sandbox unavailable on Linux");
#else
  return expect(!tsh::PtySandbox::is_available(), "sandbox available off Linux");
#endif
}

bool test_run_immediate_exit() {
  const auto log_path = temp_log_path("exit");
  std::filesystem::remove(log_path);
  tsh::StructuredAuditLogger audit(log_path.string());
  MockSecureChannel sc;
  sc.queue_incoming(std::vector<uint8_t>{}, tsh::SecureChannel::MsgType::PTY_EXIT);
  const std::string result = tsh::PtySession::run(sc, audit);
  std::filesystem::remove(log_path);
  return expect(result.empty(), "PTY session did not exit cleanly");
}

bool test_run_captures_child_output() {
  const auto log_path = temp_log_path("output");
  std::filesystem::remove(log_path);
  tsh::StructuredAuditLogger audit(log_path.string());
  MockSecureChannel sc;
  sc.queue_incoming("echo TSH_PTY_OUTPUT_TEST\nexit\n",
                    tsh::SecureChannel::MsgType::PTY_INPUT);

  const std::string result = tsh::PtySession::run(sc, audit);
  const auto sent = sc.outgoing();
  bool saw_output = false;
  for (const auto &message : sent) {
    if (message.type != tsh::SecureChannel::MsgType::PTY_OUTPUT) {
      continue;
    }
    const std::string text(message.payload.begin(), message.payload.end());
    if (text.find("TSH_PTY_OUTPUT_TEST") != std::string::npos) {
      saw_output = true;
    }
  }
  std::filesystem::remove(log_path);
  return expect(result.empty(), "PTY session returned error") &&
         expect(saw_output, "PTY output message was not captured");
}

bool run_test(const std::string &name, const std::function<bool()> &test) {
  bool passed = false;
  try {
    passed = test();
  } catch (const std::exception &ex) {
    std::cerr << "    unexpected exception: " << ex.what() << '\n';
  } catch (...) {
    std::cerr << "    unexpected non-standard exception\n";
  }
  std::cout << (passed ? "PASS " : "FAIL ") << name << '\n';
  return passed;
}

} // namespace

int main() {
#ifndef __linux__
  std::cout << "PASS skipped_non_linux\n";
  return 0;
#else
  int failures = 0;
  failures += !run_test("pty_sandbox_available", test_sandbox_available_on_linux);
  failures += !run_test("pty_run_immediate_exit", test_run_immediate_exit);
  failures += !run_test("pty_run_captures_output", test_run_captures_child_output);

  if (failures == 0) {
    std::cout << "ALL TESTS PASS\n";
    return 0;
  }
  std::cout << "TESTS FAIL\n";
  return 1;
#endif
}
