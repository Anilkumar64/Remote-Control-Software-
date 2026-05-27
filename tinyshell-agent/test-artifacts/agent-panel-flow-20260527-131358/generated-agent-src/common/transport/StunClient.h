#pragma once
// ─────────────────────────────────────────────────────────────────────────────
//  StunClient.h  —  RFC 5389 STUN Binding Request (no external lib needed)
//
//  Usage:
//    StunEndpoint ep;
//    bool ok = StunClient::discover("stun:stun.l.google.com:19302", ep);
//    // ep.ip  = "203.0.113.42"
//    // ep.port = 54321
//
//  The implementation is a single-header, zero-dependency STUN client.
//  It opens a UDP socket, sends a Binding Request, parses the
//  XOR-MAPPED-ADDRESS attribute from the response, then closes the socket.  No
//  threads required.
//
//  This sits entirely below SecureChannel — the crypto layer is unchanged.
// ─────────────────────────────────────────────────────────────────────────────

#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <netdb.h>
#include <string>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace tsh {

struct StunEndpoint {
  std::string ip;
  uint16_t port = 0;
  bool valid() const { return !ip.empty() && port != 0; }
  std::string to_string() const { return ip + ":" + std::to_string(port); }
};

class StunClient {
public:
  // ── Public API ──────────────────────────────────────────────────────────
  // Parses stun URIs: "stun:host:port" or "stuns:host:port"
  // Falls back to port 3478 if not specified.
  static bool discover(const std::string &stun_uri, StunEndpoint &out,
                       int timeout_ms = 4000) {
    std::string host;
    uint16_t port = 3478;
    if (!parse_stun_uri(stun_uri, host, port)) {
      std::cerr << "[StunClient] Bad URI: " << stun_uri << "\n";
      return false;
    }
    return query(host, port, out, timeout_ms);
  }

private:
  // ── STUN constants (RFC 5389) ────────────────────────────────────────────
  static constexpr uint16_t kBindingRequest = 0x0001;
  static constexpr uint32_t kMagicCookie = 0x2112A442;
  static constexpr uint16_t kAttrXorMapped = 0x0020;
  static constexpr uint16_t kAttrMappedAddr = 0x0001;
  static constexpr std::size_t kHeaderSize = 20;
  static constexpr std::size_t kMaxResponse = 512;

  static bool parse_stun_uri(const std::string &uri, std::string &host,
                             uint16_t &port) {
    // Accept: stun:host:port  stuns:host:port  host:port  host
    std::string rest = uri;
    if (rest.rfind("stuns:", 0) == 0)
      rest = rest.substr(6);
    else if (rest.rfind("stun:", 0) == 0)
      rest = rest.substr(5);

    const auto colon = rest.rfind(':');
    if (colon != std::string::npos) {
      const std::string port_str = rest.substr(colon + 1);
      try {
        const int p = std::stoi(port_str);
        if (p > 0 && p < 65536) {
          port = static_cast<uint16_t>(p);
          host = rest.substr(0, colon);
          return !host.empty();
        }
      } catch (...) {
      }
    }
    host = rest;
    return !host.empty();
  }

  static bool query(const std::string &host, uint16_t port, StunEndpoint &out,
                    int timeout_ms) {
    // ── Resolve host ─────────────────────────────────────────────────────
    addrinfo hints{};
    hints.ai_family = AF_INET; // IPv4 only for simplicity
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo *res = nullptr;
    const std::string port_str = std::to_string(port);
    if (getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res) != 0) {
      std::cerr << "[StunClient] Cannot resolve: " << host << "\n";
      return false;
    }

    // ── Open UDP socket ──────────────────────────────────────────────────
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
      freeaddrinfo(res);
      return false;
    }

    // ── Build Binding Request (20-byte header, no attributes) ────────────
    // Header: [type=2][length=2][magic=4][txid=12]
    std::array<uint8_t, kHeaderSize> req{};
    req[0] = 0x00;
    req[1] = 0x01; // Binding Request
    req[2] = 0x00;
    req[3] = 0x00; // message length = 0 (no attrs)
    // Magic cookie big-endian
    req[4] = 0x21;
    req[5] = 0x12;
    req[6] = 0xA4;
    req[7] = 0x42;
    // Transaction ID — 12 random bytes (just incrementing for simplicity)
    for (int i = 8; i < 20; ++i)
      req[i] = static_cast<uint8_t>(i * 7 + 3);

    // ── Send ─────────────────────────────────────────────────────────────
    if (sendto(fd, req.data(), req.size(), 0, res->ai_addr, res->ai_addrlen) !=
        static_cast<ssize_t>(req.size())) {
      freeaddrinfo(res);
      close(fd);
      return false;
    }
    freeaddrinfo(res);

    // ── Wait for response with timeout ───────────────────────────────────
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    const int ready = select(fd + 1, &rfds, nullptr, nullptr, &tv);
    if (ready <= 0) {
      std::cerr << "[StunClient] No response from STUN server\n";
      close(fd);
      return false;
    }

    // ── Read response ─────────────────────────────────────────────────────
    std::array<uint8_t, kMaxResponse> buf{};
    const ssize_t n = recv(fd, buf.data(), buf.size(), 0);
    close(fd);
    if (n < static_cast<ssize_t>(kHeaderSize))
      return false;

    // Verify magic cookie
    if (buf[4] != 0x21 || buf[5] != 0x12 || buf[6] != 0xA4 || buf[7] != 0x42)
      return false;

    // ── Parse attributes ─────────────────────────────────────────────────
    const uint16_t msg_len = (static_cast<uint16_t>(buf[2]) << 8) | buf[3];
    const std::size_t total = kHeaderSize + msg_len;
    if (total > static_cast<std::size_t>(n))
      return false;

    std::size_t pos = kHeaderSize;
    while (pos + 4 <= total) {
      const uint16_t attr_type =
          (static_cast<uint16_t>(buf[pos]) << 8) | buf[pos + 1];
      const uint16_t attr_len =
          (static_cast<uint16_t>(buf[pos + 2]) << 8) | buf[pos + 3];
      pos += 4;
      if (pos + attr_len > total)
        break;

      if (attr_type == kAttrXorMapped && attr_len >= 8) {
        // XOR-MAPPED-ADDRESS: [reserved][family][port^magic_hi][ip^magic]
        if (buf[pos + 1] != 0x01)
          break; // only IPv4
        const uint16_t xport =
            (static_cast<uint16_t>(buf[pos + 2]) << 8) | buf[pos + 3];
        out.port = xport ^ static_cast<uint16_t>(kMagicCookie >> 16);
        uint32_t xip = 0;
        std::memcpy(&xip, buf.data() + pos + 4, 4);
        uint32_t magic_net = htonl(kMagicCookie);
        uint32_t real_ip = xip ^ magic_net;
        char ipbuf[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &real_ip, ipbuf, INET_ADDRSTRLEN);
        out.ip = ipbuf;
        return true;
      }

      if (attr_type == kAttrMappedAddr && attr_len >= 8 && out.ip.empty()) {
        // Fallback: un-XOR'd MAPPED-ADDRESS
        if (buf[pos + 1] != 0x01)
          break;
        out.port = (static_cast<uint16_t>(buf[pos + 2]) << 8) | buf[pos + 3];
        uint32_t ip_net = 0;
        std::memcpy(&ip_net, buf.data() + pos + 4, 4);
        char ipbuf[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &ip_net, ipbuf, INET_ADDRSTRLEN);
        out.ip = ipbuf;
        // Don't return yet — XOR-MAPPED-ADDRESS preferred
      }

      // Attributes are padded to 4 bytes
      pos += (attr_len + 3) & ~3u;
    }

    return out.valid();
  }
};

} // namespace tsh
