#pragma once
// ─────────────────────────────────────────────────────────────────────────────
//  NatTraversal.h  —  Orchestrator: STUN metadata → direct TCP → TURN relay
//
//  Used by BOTH the agent (to discover its own public endpoint before sending
//  enrollment beacons) AND the controller (to connect to a remote agent).
//
//  Connection strategy (for controller→agent):
//    1. Try TCP to the agent's public IP:TCP-port directly (works when the
//       agent's router allows inbound on that port, or both are on the same
//       network).
//    2. Report configured TURN as unsupported for the TCP command channel.
//       The current TurnRelay helper is UDP-only; a TCP relay or reverse
//       tunnel is required before hard-NAT command-channel fallback can work.
//
//  For the agent's call-home:  NatTraversal::discover_self() is called once
//  at startup to populate the public endpoint that goes into every enrollment
//  heartbeat.  The controller reads that endpoint from the enrollment record
//  and calls NatTraversal::connect_to_agent() to build the ITransport.
// ─────────────────────────────────────────────────────────────────────────────

#include "ITransport.h"
#include "StunClient.h"
#include "TcpTransport.h"
#include "TurnRelay.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <memory>
#include <netdb.h>
#include <string>
#include <sys/socket.h>
#include <utility>
#include <unistd.h>

namespace tsh {

struct NatConfig {
  std::string stun_url; // "stun:host:port"
  std::string turn_url; // "turn:host:port"
  std::string turn_username;
  std::string turn_password;
};

class NatTraversal {
public:
  // ── Agent: discover own public endpoint before first beacon ──────────────
  // Returns true and fills out `ep` on success.
  // On failure returns false — agent falls back to hostname/LAN only.
  static bool discover_self(const NatConfig &cfg, StunEndpoint &ep) {
    if (cfg.stun_url.empty()) {
      std::cerr << "[NAT] No STUN server configured — skipping discovery\n";
      return false;
    }
    std::cout << "[NAT] STUN discovery via " << cfg.stun_url << "\n";
    const bool ok = StunClient::discover(cfg.stun_url, ep, 5000);
    if (ok) {
      std::cout << "[NAT] Public endpoint: " << ep.to_string() << "\n";
    } else {
      std::cerr << "[NAT] STUN discovery failed\n";
    }
    return ok;
  }

  // ── Controller: connect to a remote agent ─────────────────────────────────
  // public_tcp_port = agent's TCP listen port (usually 4444)
  // public_udp_port = legacy enrollment metadata; the agent command channel is TCP
  // cfg             = NAT config (STUN/TURN) for this agent (birth-baked)
  //
  // Returns a ready-to-use ITransport that SecureChannel can wrap.
  // Returns nullptr if all methods fail.
  static std::unique_ptr<ITransport>
  connect_to_agent(const std::string &peer_ip,
                   uint16_t public_tcp_port,
                   uint16_t public_udp_port,
                   const NatConfig &cfg) {

    // ── Strategy 1: Direct TCP ────────────────────────────────────────────
    std::cout << "[NAT] Attempting direct TCP to " << peer_ip << ":"
              << public_tcp_port << "\n";
    {
      auto transport = try_direct_tcp(peer_ip, public_tcp_port, 4000);
      if (transport) {
        std::cout << "[NAT] Direct TCP connection established\n";
        return transport;
      }
    }

    if (!cfg.stun_url.empty() && public_udp_port != 0) {
      std::cout << "[NAT] UDP hole-punch skipped: agent command channel has "
                   "no UDP listener\n";
    }

    // ── Strategy 2: TURN relay ────────────────────────────────────────────
    if (!cfg.turn_url.empty()) {
      std::cout << "[NAT] TURN relay skipped: current TURN transport is UDP, "
                   "but the agent command channel listens on TCP port "
                << public_tcp_port << "\n";
    }

    std::cerr << "[NAT] All connection strategies failed for " << peer_ip << ":"
              << public_tcp_port << "\n";
    return nullptr;
  }

  // ── Agent: make a TURN relay to call home (reverse: agent→controller) ───
  // Used when the controller's endpoint is behind a hard NAT and the agent
  // needs a relay to POST enrollment beacons reliably.
  // Returns the relay's assigned IP:port which gets included in the beacon.
  static std::pair<std::string, uint16_t>
  allocate_relay_for_agent(const NatConfig &cfg,
                           const std::string &controller_ip,
                           uint16_t controller_port) {
    if (cfg.turn_url.empty())
      return {};
    TurnRelay::Config tc;
    tc.turn_url = cfg.turn_url;
    tc.username = cfg.turn_username;
    tc.password = cfg.turn_password;
    tc.peer_ip = controller_ip;
    tc.peer_port = controller_port;
    auto relay = TurnRelay::connect(tc);
    if (!relay)
      return {};
    return {relay->relay_ip(), relay->relay_port()};
  }

private:
  // ── Direct TCP (unchanged path — nothing new for simple cases) ────────────
  static std::unique_ptr<ITransport>
  try_direct_tcp(const std::string &host, uint16_t port, int timeout_ms) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *res = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) !=
        0)
      return nullptr;

    int fd = -1;
    for (addrinfo *rp = res; rp; rp = rp->ai_next) {
      fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
      if (fd < 0)
        continue;

      // Non-blocking connect with timeout
      if (connect_with_timeout(fd, rp->ai_addr, rp->ai_addrlen, timeout_ms)) {
        freeaddrinfo(res);
        return std::make_unique<TcpTransport>(fd);
      }
      ::close(fd);
      fd = -1;
    }
    freeaddrinfo(res);
    return nullptr;
  }

  // ── Non-blocking connect with timeout ────────────────────────────────────
  static bool connect_with_timeout(int fd, const sockaddr *addr,
                                   socklen_t addrlen, int timeout_ms) {
    // Set socket non-blocking
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
      return false;
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
      return false;

    const int rc = connect(fd, addr, addrlen);
    if (rc == 0) {
      // Immediate success (same machine)
      fcntl(fd, F_SETFL, flags); // restore blocking
      return true;
    }
    if (errno != EINPROGRESS)
      return false;

    fd_set wfds, efds;
    FD_ZERO(&wfds);
    FD_SET(fd, &wfds);
    FD_ZERO(&efds);
    FD_SET(fd, &efds);
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};

    if (select(fd + 1, nullptr, &wfds, &efds, &tv) <= 0)
      return false;
    if (FD_ISSET(fd, &efds))
      return false;

    int err = 0;
    socklen_t elen = sizeof(err);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen) != 0)
      return false;
    if (err != 0)
      return false;

    fcntl(fd, F_SETFL, flags); // restore blocking
    return true;
  }
};

} // namespace tsh
