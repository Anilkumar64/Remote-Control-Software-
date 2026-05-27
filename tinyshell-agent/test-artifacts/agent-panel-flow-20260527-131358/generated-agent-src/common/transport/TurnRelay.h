#pragma once
// ─────────────────────────────────────────────────────────────────────────────
//  TurnRelay.h  —  RFC 5766 TURN client (Allocate + ChannelBind + Send/Data)
//
//  Provides a thin wrapper that:
//    1. Authenticates with the TURN server (long-term credential mechanism)
//    2. Allocates a relay address
//    3. Binds a channel to the peer (agent or controller)
//    4. Exposes send()/recv() compatible with ITransport so SecureChannel
//       drops in unchanged
//
//  All traffic through TURN is the already-encrypted TLS payload from
//  SecureChannel — the TURN operator sees nothing but opaque bytes.
//
//  ── No external library required ─────────────────────────────────────────
//  Built purely on POSIX sockets + OpenSSL for HMAC-SHA1 (TURN auth).
// ─────────────────────────────────────────────────────────────────────────────

#include "ITransport.h"
#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <netdb.h>
#include <openssl/hmac.h>
#include <openssl/md5.h>
#include <openssl/sha.h>
#include <stdexcept>
#include <string>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace tsh {

// ── STUN/TURN message builder
// ─────────────────────────────────────────────────
struct StunMsg {
  static constexpr uint32_t kMagic = 0x2112A442;

  std::vector<uint8_t> buf;

  StunMsg(uint16_t method, const std::array<uint8_t, 12> &txid) {
    buf.resize(20, 0);
    buf[0] = static_cast<uint8_t>(method >> 8);
    buf[1] = static_cast<uint8_t>(method & 0xFF);
    buf[2] = 0;
    buf[3] = 0; // length, filled later
    buf[4] = 0x21;
    buf[5] = 0x12;
    buf[6] = 0xA4;
    buf[7] = 0x42;
    std::copy(txid.begin(), txid.end(), buf.begin() + 8);
  }

  void add_attr(uint16_t type, const uint8_t *data, uint16_t len) {
    const uint16_t padded = static_cast<uint16_t>((len + 3) & ~3u);
    const std::size_t old = buf.size();
    buf.resize(old + 4 + padded, 0);
    buf[old] = static_cast<uint8_t>(type >> 8);
    buf[old + 1] = static_cast<uint8_t>(type & 0xFF);
    buf[old + 2] = static_cast<uint8_t>(len >> 8);
    buf[old + 3] = static_cast<uint8_t>(len & 0xFF);
    std::copy(data, data + len, buf.begin() + old + 4);
    // Update length field
    const uint16_t msg_len = static_cast<uint16_t>(buf.size() - 20);
    buf[2] = static_cast<uint8_t>(msg_len >> 8);
    buf[3] = static_cast<uint8_t>(msg_len & 0xFF);
  }

  void add_attr_str(uint16_t type, const std::string &s) {
    add_attr(type, reinterpret_cast<const uint8_t *>(s.data()),
             static_cast<uint16_t>(s.size()));
  }

  void add_attr_u32(uint16_t type, uint32_t val) {
    uint8_t v[4];
    v[0] = static_cast<uint8_t>(val >> 24);
    v[1] = static_cast<uint8_t>(val >> 16);
    v[2] = static_cast<uint8_t>(val >> 8);
    v[3] = static_cast<uint8_t>(val & 0xFF);
    add_attr(type, v, 4);
  }

  // Append MESSAGE-INTEGRITY (HMAC-SHA1 over the message with key)
  void add_integrity(const std::vector<uint8_t> &key) {
    // Set length as if integrity is already appended (per RFC 5389 §15.4)
    const uint16_t msg_len_with_mi =
        static_cast<uint16_t>(buf.size() - 20 + 24);
    buf[2] = static_cast<uint8_t>(msg_len_with_mi >> 8);
    buf[3] = static_cast<uint8_t>(msg_len_with_mi & 0xFF);

    unsigned char hmac[20] = {};
    unsigned int hmac_len = 20;
    HMAC(EVP_sha1(), key.data(), static_cast<int>(key.size()), buf.data(),
         buf.size(), hmac, &hmac_len);
    add_attr(0x0008 /*MESSAGE-INTEGRITY*/, hmac, 20);
  }

  // FINGERPRINT (CRC32 XOR 0x5354554e)
  void add_fingerprint() {
    const uint16_t len_with_fp = static_cast<uint16_t>(buf.size() - 20 + 8);
    buf[2] = static_cast<uint8_t>(len_with_fp >> 8);
    buf[3] = static_cast<uint8_t>(len_with_fp & 0xFF);
    const uint32_t crc = crc32_of(buf) ^ 0x5354554eu;
    add_attr_u32(0x8028 /*FINGERPRINT*/, crc);
  }

private:
  static uint32_t crc32_of(const std::vector<uint8_t> &d) {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint8_t b : d) {
      crc ^= b;
      for (int i = 0; i < 8; ++i)
        crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
    }
    return crc ^ 0xFFFFFFFFu;
  }
};

// ─────────────────────────────────────────────────────────────────────────────
class TurnRelay : public ITransport {
public:
  struct Config {
    std::string turn_url; // "turn:host:port"
    std::string username;
    std::string password;
    std::string peer_ip; // peer's public IP (from enrollment record)
    uint16_t peer_port = 0;
  };

  // ── Factory: allocate relay and bind channel to peer ─────────────────────
  // Returns nullptr on failure.
  static std::unique_ptr<TurnRelay> connect(const Config &cfg) {
    std::string host;
    uint16_t port = 3478;
    parse_turn_uri(cfg.turn_url, host, port);

    // Resolve and connect UDP to TURN server
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo *res = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) !=
        0) {
      std::cerr << "[TURN] Cannot resolve: " << host << "\n";
      return nullptr;
    }

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
      freeaddrinfo(res);
      return nullptr;
    }

    bool connected = false;
    for (addrinfo *rp = res; rp; rp = rp->ai_next) {
      if (::connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) {
        connected = true;
        break;
      }
    }
    freeaddrinfo(res);

    if (!connected) {
      ::close(fd);
      return nullptr;
    }

    auto relay = std::unique_ptr<TurnRelay>(new TurnRelay(fd, cfg));
    if (!relay->do_allocate())
      return nullptr;
    if (!relay->do_channel_bind(cfg.peer_ip, cfg.peer_port))
      return nullptr;
    std::cout << "[TURN] Relay allocated. Relay addr: " << relay->relay_ip_
              << ":" << relay->relay_port_ << "\n";
    return relay;
  }

  // ── ITransport ────────────────────────────────────────────────────────────
  bool send(const void *buffer, size_t length) override {
    if (length > 65535)
      return false;

    const auto *data = static_cast<const uint8_t *>(buffer);

    // ChannelData format: [channel_number:2][length:2][data]
    // Channel 0x4000 is bound to the peer
    std::vector<uint8_t> pkt(4 + length);
    pkt[0] = 0x40;
    pkt[1] = 0x00; // channel 0x4000
    pkt[2] = static_cast<uint8_t>(length >> 8);
    pkt[3] = static_cast<uint8_t>(length & 0xFF);
    std::copy(data, data + length, pkt.data() + 4);
    const ssize_t n = ::send(fd_, pkt.data(), pkt.size(), 0);
    return n == static_cast<ssize_t>(pkt.size());
  }

  bool recv(void *buffer, size_t length) override {
    // Pull from internal buffer first
    while (recv_buf_.size() < length) {
      if (!recv_one_packet())
        return false;
    }
    auto *out = static_cast<uint8_t *>(buffer);
    std::copy(recv_buf_.begin(), recv_buf_.begin() + length, out);
    recv_buf_.erase(recv_buf_.begin(), recv_buf_.begin() + length);
    return true;
  }

  int raw_fd() const override { return fd_; }

  std::string relay_ip() const { return relay_ip_; }
  uint16_t relay_port() const { return relay_port_; }

  ~TurnRelay() override {
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
  }

private:
  TurnRelay(int fd, const Config &cfg) : fd_(fd), cfg_(cfg) {
    // Pre-compute long-term credential key = MD5("user:realm:password")
  }

  // ── TURN Allocate (RFC 5766 §6) ──────────────────────────────────────────
  bool do_allocate() {
    // First attempt — no credentials yet
    auto txid = make_txid();
    StunMsg req(0x0003 /*Allocate*/, txid);
    req.add_attr_u32(0x0019 /*REQUESTED-TRANSPORT*/, 0x11000000); // UDP
    if (!send_stun(req.buf))
      return false;

    std::vector<uint8_t> resp;
    if (!recv_stun(resp, 4000))
      return false;

    // Expect 401 Unauthorized with realm + nonce
    uint16_t code = stun_error_code(resp);
    if (code != 401) {
      std::cerr << "[TURN] Expected 401, got " << code << "\n";
      return false;
    }
    realm_ = stun_attr_string(resp, 0x0014 /*REALM*/);
    nonce_ = stun_attr_string(resp, 0x0015 /*NONCE*/);
    if (realm_.empty() || nonce_.empty())
      return false;

    // Derive long-term key = MD5(username ":" realm ":" password)
    const std::string key_str =
        cfg_.username + ":" + realm_ + ":" + cfg_.password;
    unsigned char md5[EVP_MAX_MD_SIZE] = {};
    unsigned int md5_len = 0;
    if (EVP_Digest(key_str.data(), key_str.size(), md5, &md5_len, EVP_md5(),
                   nullptr) != 1 ||
        md5_len != MD5_DIGEST_LENGTH) {
      return false;
    }
    lt_key_.assign(md5, md5 + md5_len);

    // Second attempt — with credentials
    txid = make_txid();
    StunMsg req2(0x0003, txid);
    req2.add_attr_u32(0x0019, 0x11000000);
    req2.add_attr_str(0x0006 /*USERNAME*/, cfg_.username);
    req2.add_attr_str(0x0014 /*REALM*/, realm_);
    req2.add_attr_str(0x0015 /*NONCE*/, nonce_);
    req2.add_integrity(lt_key_);
    if (!send_stun(req2.buf))
      return false;

    std::vector<uint8_t> resp2;
    if (!recv_stun(resp2, 5000))
      return false;

    const uint16_t mtype = (static_cast<uint16_t>(resp2[0]) << 8) | resp2[1];
    if (mtype != 0x0103 /*AllocateSuccess*/) {
      std::cerr << "[TURN] Allocate failed, type=0x" << std::hex << mtype
                << std::dec << "\n";
      return false;
    }

    // Parse XOR-RELAYED-ADDRESS (0x0016)
    return parse_xor_address(resp2, 0x0016, relay_ip_, relay_port_);
  }

  // ── ChannelBind (RFC 5766 §11) ────────────────────────────────────────────
  bool do_channel_bind(const std::string &peer_ip, uint16_t peer_port) {
    auto txid = make_txid();
    StunMsg req(0x0009 /*ChannelBind*/, txid);

    // CHANNEL-NUMBER attribute: 0x000C, value = 0x4000 (2 bytes + 2 reserved)
    const uint8_t ch[4] = {0x40, 0x00, 0x00, 0x00};
    req.add_attr(0x000C, ch, 4);

    // XOR-PEER-ADDRESS attribute: 0x0012
    add_xor_peer_address(req, peer_ip, peer_port, txid);

    req.add_attr_str(0x0006, cfg_.username);
    req.add_attr_str(0x0014, realm_);
    req.add_attr_str(0x0015, nonce_);
    req.add_integrity(lt_key_);

    if (!send_stun(req.buf))
      return false;

    std::vector<uint8_t> resp;
    if (!recv_stun(resp, 5000))
      return false;

    const uint16_t mtype = (static_cast<uint16_t>(resp[0]) << 8) | resp[1];
    if (mtype != 0x0109 /*ChannelBindSuccess*/) {
      std::cerr << "[TURN] ChannelBind failed, type=0x" << std::hex << mtype
                << std::dec << "\n";
      return false;
    }
    return true;
  }

  // ── ChannelData recv loop ─────────────────────────────────────────────────
  bool recv_one_packet() {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd_, &rfds);
    timeval tv{30, 0}; // 30s receive timeout
    if (select(fd_ + 1, &rfds, nullptr, nullptr, &tv) <= 0)
      return false;

    std::array<uint8_t, 65535> raw{};
    const ssize_t n = ::recv(fd_, raw.data(), raw.size(), 0);
    if (n < 4)
      return false;

    const uint16_t chan = (static_cast<uint16_t>(raw[0]) << 8) | raw[1];
    if ((chan & 0xC000) != 0x4000)
      return false; // not a ChannelData

    const uint16_t dlen = (static_cast<uint16_t>(raw[2]) << 8) | raw[3];
    if (n < 4 + dlen)
      return false;

    recv_buf_.insert(recv_buf_.end(), raw.begin() + 4, raw.begin() + 4 + dlen);
    return true;
  }

  // ── Wire helpers ──────────────────────────────────────────────────────────
  bool send_stun(const std::vector<uint8_t> &msg) {
    return ::send(fd_, msg.data(), msg.size(), 0) ==
           static_cast<ssize_t>(msg.size());
  }

  bool recv_stun(std::vector<uint8_t> &out, int timeout_ms) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd_, &rfds);
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    if (select(fd_ + 1, &rfds, nullptr, nullptr, &tv) <= 0)
      return false;
    std::array<uint8_t, 4096> buf{};
    const ssize_t n = ::recv(fd_, buf.data(), buf.size(), 0);
    if (n < 20)
      return false;
    out.assign(buf.begin(), buf.begin() + n);
    return true;
  }

  // ── Attribute parsers ────────────────────────────────────────────────────
  static uint16_t stun_error_code(const std::vector<uint8_t> &msg) {
    if (msg.size() < 20)
      return 0;
    const uint16_t msg_len = (static_cast<uint16_t>(msg[2]) << 8) | msg[3];
    std::size_t pos = 20;
    const std::size_t total = 20 + msg_len;
    while (pos + 4 <= total && pos + 4 <= msg.size()) {
      const uint16_t t = (static_cast<uint16_t>(msg[pos]) << 8) | msg[pos + 1];
      const uint16_t l =
          (static_cast<uint16_t>(msg[pos + 2]) << 8) | msg[pos + 3];
      pos += 4;
      if (t == 0x0009 /*ERROR-CODE*/ && l >= 4) {
        const int cls = msg[pos + 2] & 0x07;
        const int number = msg[pos + 3];
        return static_cast<uint16_t>(cls * 100 + number);
      }
      pos += (l + 3) & ~3u;
    }
    return 0;
  }

  static std::string stun_attr_string(const std::vector<uint8_t> &msg,
                                      uint16_t attr_type) {
    if (msg.size() < 20)
      return {};
    const uint16_t msg_len = (static_cast<uint16_t>(msg[2]) << 8) | msg[3];
    std::size_t pos = 20;
    const std::size_t total = 20 + msg_len;
    while (pos + 4 <= total && pos + 4 <= msg.size()) {
      const uint16_t t = (static_cast<uint16_t>(msg[pos]) << 8) | msg[pos + 1];
      const uint16_t l =
          (static_cast<uint16_t>(msg[pos + 2]) << 8) | msg[pos + 3];
      pos += 4;
      if (t == attr_type && pos + l <= msg.size())
        return std::string(msg.begin() + pos, msg.begin() + pos + l);
      pos += (l + 3) & ~3u;
    }
    return {};
  }

  static bool parse_xor_address(const std::vector<uint8_t> &msg,
                                uint16_t attr_type, std::string &ip_out,
                                uint16_t &port_out) {
    if (msg.size() < 20)
      return false;
    const uint16_t msg_len = (static_cast<uint16_t>(msg[2]) << 8) | msg[3];
    std::size_t pos = 20;
    const std::size_t total = 20 + msg_len;
    while (pos + 4 <= total && pos + 4 <= msg.size()) {
      const uint16_t t = (static_cast<uint16_t>(msg[pos]) << 8) | msg[pos + 1];
      const uint16_t l =
          (static_cast<uint16_t>(msg[pos + 2]) << 8) | msg[pos + 3];
      pos += 4;
      if (t == attr_type && l >= 8 && msg[pos + 1] == 0x01 /*IPv4*/) {
        const uint16_t xport =
            (static_cast<uint16_t>(msg[pos + 2]) << 8) | msg[pos + 3];
        port_out = xport ^ static_cast<uint16_t>(0x2112A442 >> 16);
        uint32_t xip = 0;
        std::memcpy(&xip, msg.data() + pos + 4, 4);
        const uint32_t magic_net = htonl(0x2112A442u);
        const uint32_t real_ip = xip ^ magic_net;
        char ipbuf[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &real_ip, ipbuf, INET_ADDRSTRLEN);
        ip_out = ipbuf;
        return true;
      }
      pos += (l + 3) & ~3u;
    }
    return false;
  }

  static void add_xor_peer_address(StunMsg &msg, const std::string &peer_ip,
                                   uint16_t peer_port,
                                   const std::array<uint8_t, 12> &) {
    // XOR-PEER-ADDRESS: [0x00][family=0x01][port^magic_hi][ip^magic]
    uint8_t attr[8] = {0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    const uint16_t xport = peer_port ^ static_cast<uint16_t>(0x2112A442 >> 16);
    attr[2] = static_cast<uint8_t>(xport >> 8);
    attr[3] = static_cast<uint8_t>(xport & 0xFF);
    in_addr ia{};
    inet_pton(AF_INET, peer_ip.c_str(), &ia);
    const uint32_t magic_net = htonl(0x2112A442u);
    const uint32_t xip = ia.s_addr ^ magic_net;
    std::memcpy(attr + 4, &xip, 4);
    msg.add_attr(0x0012 /*XOR-PEER-ADDRESS*/, attr, 8);
  }

  static std::array<uint8_t, 12> make_txid() {
    static uint64_t counter = 1;
    std::array<uint8_t, 12> id{};
    const uint64_t v = counter++;
    std::memcpy(id.data(), &v, 8);
    return id;
  }

  static void parse_turn_uri(const std::string &uri, std::string &host,
                             uint16_t &port) {
    std::string rest = uri;
    if (rest.rfind("turns:", 0) == 0) {
      rest = rest.substr(6);
      port = 5349;
    } else if (rest.rfind("turn:", 0) == 0)
      rest = rest.substr(5);
    // strip ?transport=udp suffix
    const auto q = rest.find('?');
    if (q != std::string::npos)
      rest = rest.substr(0, q);
    const auto colon = rest.rfind(':');
    if (colon != std::string::npos) {
      try {
        const int p = std::stoi(rest.substr(colon + 1));
        if (p > 0 && p < 65536) {
          port = static_cast<uint16_t>(p);
        }
        host = rest.substr(0, colon);
        return;
      } catch (...) {
      }
    }
    host = rest;
  }

  int fd_ = -1;
  Config cfg_;
  std::string realm_;
  std::string nonce_;
  std::vector<uint8_t> lt_key_;
  std::string relay_ip_;
  uint16_t relay_port_ = 0;
  std::vector<uint8_t> recv_buf_;
};

} // namespace tsh
