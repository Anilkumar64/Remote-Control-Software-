#include "common/transport/TcpTransport.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

namespace {

bool make_socketpair(int (&fds)[2]) {
  return ::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0;
}

void close_fd(int &fd) {
  if (fd != -1) {
    ::close(fd);
    fd = -1;
  }
}

bool test_send_receive_socketpair() {
  int fds[2] = {-1, -1};
  if (!make_socketpair(fds)) {
    return false;
  }

  tsh::TcpTransport left(fds[0]);
  tsh::TcpTransport right(fds[1]);

  const std::array<uint8_t, 6> sent = {{0x00, 0x10, 0x20, 0x7f, 0x80, 0xff}};
  std::array<uint8_t, sent.size()> received = {};

  return left.send(sent.data(), sent.size()) &&
         right.recv(received.data(), received.size()) &&
         received == sent;
}

bool test_send_zero_bytes() {
  int fds[2] = {-1, -1};
  if (!make_socketpair(fds)) {
    return false;
  }

  tsh::TcpTransport left(fds[0]);
  tsh::TcpTransport right(fds[1]);
  const uint8_t byte = 0;

  return right.raw_fd() == fds[1] && left.send(&byte, 0);
}

bool test_receive_closed_socket_returns_false() {
  int fds[2] = {-1, -1};
  if (!make_socketpair(fds)) {
    return false;
  }

  tsh::TcpTransport receiver(fds[0]);
  close_fd(fds[1]);

  uint8_t byte = 0;
  return !receiver.recv(&byte, 1);
}

bool test_raw_fd_reports_socket() {
  int fds[2] = {-1, -1};
  if (!make_socketpair(fds)) {
    return false;
  }

  const int expected_fd = fds[0];
  tsh::TcpTransport transport(fds[0]);
  close_fd(fds[1]);

  return transport.raw_fd() == expected_fd;
}

bool run_test(const std::string &name, bool (*test)()) {
  const bool passed = test();
  std::cout << (passed ? "PASS" : "FAIL") << " " << name << '\n';
  return passed;
}

} // namespace

int main() {
  bool all_passed = true;
  all_passed &= run_test("send_and_receive_socketpair", test_send_receive_socketpair);
  all_passed &= run_test("send_zero_bytes", test_send_zero_bytes);
  all_passed &= run_test("receive_closed_socket_returns_false",
                         test_receive_closed_socket_returns_false);
  all_passed &= run_test("raw_fd_reports_socket", test_raw_fd_reports_socket);

  return all_passed ? 0 : 1;
}
