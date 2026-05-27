#include "Client.h"
#include "../common/ControllerIdentity.h"
#include "../common/SecureChannel.h"
#include "../common/transport/NatTraversal.h"
#include "../common/transport/TcpTransport.h"
#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <netdb.h>
#include <string>
#include <cstring>
#include <sys/socket.h>
#include <termios.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

struct AgentEnrollmentRecord {
  std::string public_ip;
  uint16_t public_tcp_port = 4444;
  uint16_t public_udp_port = 0;
  std::string server_pubkey_sha256;
  std::string client_cert_path;
  std::string client_key_path;
  tsh::NatConfig nat_cfg;
  bool found = false;
  bool has_endpoint = false;
};

std::string json_string_field(const std::string &body, const std::string &key);

std::string trim(std::string s) {
  const auto a = std::find_if_not(
      s.begin(), s.end(), [](unsigned char c) { return std::isspace(c); });
  const auto b = std::find_if_not(s.rbegin(), s.rend(), [](unsigned char c) {
                   return std::isspace(c);
                 }).base();
  return (a < b) ? std::string(a, b) : "";
}

bool usable_endpoint_text(const std::string &value) {
  const std::string v = trim(value);
  return !v.empty() && v != "unknown" && v != "0.0.0.0" && v != "::";
}

std::string first_usable_string_field(const std::string &object,
                                      const std::vector<std::string> &keys) {
  for (const std::string &key : keys) {
    const std::string value = json_string_field(object, key);
    if (usable_endpoint_text(value))
      return trim(value);
  }
  return {};
}

// raw terminal so PTY sessions work properly
class RawTerminal {
public:
  RawTerminal() {
    active_ = isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &orig_) == 0;
    if (!active_)
      return;
    termios raw = orig_;
    raw.c_lflag &= ~(ICANON | ECHO);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0)
      active_ = false;
  }
  ~RawTerminal() {
    if (active_)
      tcsetattr(STDIN_FILENO, TCSANOW, &orig_);
  }

private:
  termios orig_{};
  bool active_ = false;
};

void run_shell_session(SecureChannel &sc) {
  std::cout << "Entering remote shell. Press Ctrl-] to exit.\n";
  RawTerminal raw;
  std::atomic<bool> active{true};

  std::thread reader([&]() {
    while (active.load()) {
      std::vector<uint8_t> resp;
      SecureChannel::MsgType rtype;
      if (!sc.receive_message(resp, rtype)) {
        active.store(false);
        break;
      }
      if (rtype == SecureChannel::MsgType::PTY_OUTPUT ||
          rtype == SecureChannel::MsgType::PTY_EXIT) {
        std::cout.write(reinterpret_cast<const char *>(resp.data()),
                        static_cast<std::streamsize>(resp.size()));
        std::cout.flush();
      }
      if (rtype == SecureChannel::MsgType::PTY_EXIT) {
        active.store(false);
        break;
      }
    }
  });

  while (active.load()) {
    char buf[1024];
    ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
    if (n <= 0) {
      active.store(false);
      break;
    }
    for (ssize_t i = 0; i < n; ++i) {
      if (buf[i] == 0x1d) { // Ctrl-]
        active.store(false);
        sc.send_message({}, SecureChannel::MsgType::PTY_EXIT);
        break;
      }
    }
    if (!active.load())
      break;
    std::vector<uint8_t> input(buf, buf + n);
    if (!sc.send_message(input, SecureChannel::MsgType::PTY_INPUT)) {
      active.store(false);
      break;
    }
  }

  if (reader.joinable())
    reader.join();
  std::cout << "\nBack to tsh.\n";
}

std::string json_string_field(const std::string &body,
                              const std::string &key) {
  const std::string needle = "\"" + key + "\"";
  const auto key_pos = body.find(needle);
  if (key_pos == std::string::npos)
    return {};
  const auto colon = body.find(':', key_pos + needle.size());
  if (colon == std::string::npos)
    return {};
  const auto quote = body.find('"', colon + 1);
  if (quote == std::string::npos)
    return {};
  std::string out;
  bool escaped = false;
  for (std::size_t i = quote + 1; i < body.size(); ++i) {
    const char c = body[i];
    if (escaped) {
      out.push_back(c);
      escaped = false;
    } else if (c == '\\') {
      escaped = true;
    } else if (c == '"') {
      return out;
    } else {
      out.push_back(c);
    }
  }
  return {};
}

uint16_t json_uint16_field(const std::string &body, const std::string &key,
                           uint16_t fallback) {
  const std::string needle = "\"" + key + "\"";
  const auto key_pos = body.find(needle);
  if (key_pos == std::string::npos)
    return fallback;
  const auto colon = body.find(':', key_pos + needle.size());
  if (colon == std::string::npos)
    return fallback;
  const auto start = body.find_first_of("0123456789", colon + 1);
  if (start == std::string::npos)
    return fallback;
  try {
    const int value = std::stoi(body.substr(start));
    if (value > 0 && value <= 65535)
      return static_cast<uint16_t>(value);
  } catch (...) {
  }
  return fallback;
}

std::vector<std::string> json_objects(const std::string &body) {
  std::vector<std::string> objects;
  bool in_string = false;
  bool escaped = false;
  int depth = 0;
  std::size_t start = std::string::npos;
  for (std::size_t i = 0; i < body.size(); ++i) {
    const char c = body[i];
    if (in_string) {
      if (escaped)
        escaped = false;
      else if (c == '\\')
        escaped = true;
      else if (c == '"')
        in_string = false;
      continue;
    }
    if (c == '"') {
      in_string = true;
    } else if (c == '{') {
      if (depth == 0)
        start = i;
      ++depth;
    } else if (c == '}') {
      --depth;
      if (depth == 0 && start != std::string::npos)
        objects.push_back(body.substr(start, i - start + 1));
    }
  }
  return objects;
}

bool record_matches_host(const std::string &object, const std::string &host) {
  const std::vector<std::string> keys = {
      "agent_id", "id", "agent_name", "nickname", "hostname",
      "public_ip", "ip", "ip_address"};
  return std::any_of(keys.begin(), keys.end(), [&](const std::string &key) {
    return json_string_field(object, key) == host;
  });
}

std::filesystem::path agents_state_path() {
  const std::vector<std::filesystem::path> candidates = {
      std::filesystem::path("state") / "agents.json",
      std::filesystem::path("tinyshell-controller") / "state" / "agents.json",
      std::filesystem::current_path() / "state" / "agents.json",
      std::filesystem::current_path() / "tinyshell-controller" / "state" /
          "agents.json"};
  for (const auto &candidate : candidates) {
    if (std::filesystem::exists(candidate))
      return candidate;
  }
  return candidates.front();
}

AgentEnrollmentRecord load_agent_record(const std::string &host) {
  AgentEnrollmentRecord record;
  std::ifstream in(agents_state_path());
  if (!in)
    return record;
  std::string body((std::istreambuf_iterator<char>(in)),
                   std::istreambuf_iterator<char>());
  for (const std::string &object : json_objects(body)) {
    if (!record_matches_host(object, host))
      continue;
    record.found = true;
    record.public_ip =
        first_usable_string_field(object, {"public_ip", "ip", "ip_address"});
    record.public_tcp_port =
        json_uint16_field(object, "public_tcp_port",
                          json_uint16_field(object, "public_port", 4444));
    record.public_udp_port =
        json_uint16_field(object, "public_udp_port", 0);
    record.nat_cfg.turn_url = json_string_field(object, "turn_server");
    record.nat_cfg.turn_username = json_string_field(object, "turn_username");
    record.nat_cfg.turn_password = json_string_field(object, "turn_password");
    record.nat_cfg.stun_url = json_string_field(object, "stun_server");
    record.server_pubkey_sha256 =
        json_string_field(object, "server_pubkey_sha256");
    record.client_cert_path = json_string_field(object, "client_cert_path");
    if (record.client_cert_path.empty())
      record.client_cert_path = json_string_field(object, "tls_cert_path");
    record.client_key_path = json_string_field(object, "client_key_path");
    if (record.client_key_path.empty())
      record.client_key_path = json_string_field(object, "tls_key_path");
    record.has_endpoint = !record.public_ip.empty();
    return record;
  }
  return record;
}

std::unique_ptr<ITransport> direct_tcp_transport(const std::string &host,
                                                 int port) {
  int sock = -1;
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;

  addrinfo *results = nullptr;
  const std::string port_text = std::to_string(port);
  const int gai_rc =
      getaddrinfo(host.c_str(), port_text.c_str(), &hints, &results);
  if (gai_rc != 0) {
    std::cerr << "Could not resolve " << host << ": "
              << gai_strerror(gai_rc) << "\n";
    return nullptr;
  }

  for (int attempt = 1; attempt <= 3; ++attempt) {
    for (addrinfo *rp = results; rp; rp = rp->ai_next) {
      sock = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
      if (sock < 0)
        continue;
      if (connect(sock, rp->ai_addr, rp->ai_addrlen) == 0)
        break;
      close(sock);
      sock = -1;
    }
    if (sock >= 0)
      break;
    std::cerr << "Connection attempt " << attempt << " failed\n";
    std::this_thread::sleep_for(std::chrono::milliseconds(500 * attempt));
  }
  freeaddrinfo(results);

  if (sock < 0)
    return nullptr;
  return std::make_unique<TcpTransport>(sock);
}

} // namespace

Client::Client(const std::string &host, int port) : host_(host), port_(port) {}

void Client::run() {
  const auto controller_id = tsh::ControllerIdentity::load_or_create_id();

  auto record = load_agent_record(host_);
  std::unique_ptr<ITransport> transport;
  if (record.found && record.has_endpoint) {
    transport = tsh::NatTraversal::connect_to_agent(
        record.public_ip, record.public_tcp_port, record.public_udp_port,
        record.nat_cfg);
    if (!transport) {
      std::cerr << "Could not connect to enrolled agent " << host_
                << " via direct TCP; TCP TURN/reverse relay is not implemented\n";
      return;
    }
  } else {
    if (record.found) {
      std::cerr << "Enrollment record for " << host_
                << " has no usable public_ip/ip/ip_address; falling back to "
                   "the CLI host and port\n";
    }
    transport = direct_tcp_transport(host_, port_);
  }

  if (!transport) {
    std::cerr << "Could not connect to " << host_ << ":" << port_ << "\n";
    return;
  }
  if (!record.server_pubkey_sha256.empty()) {
    setenv("TSH_SERVER_PUBKEY_SHA256", record.server_pubkey_sha256.c_str(), 1);
  }
  if (!record.client_cert_path.empty()) {
    setenv("TSH_CLIENT_CERT", record.client_cert_path.c_str(), 1);
  }
  if (!record.client_key_path.empty()) {
    setenv("TSH_CLIENT_KEY", record.client_key_path.c_str(), 1);
  }

  // --- secure channel ---
  SecureChannel sc(std::move(transport));
  sc.set_peer_identity(host_ + ":" + std::to_string(port_));

  if (!sc.handshake(SecureChannel::Mode::CLIENT)) {
    std::cerr << "Handshake failed\n";
    return;
  }
  std::cout << "Connected to TinyShell server.\n";

  // --- announce identity ---
  const std::string hello = "controller-hello " + controller_id;
  sc.send_message(std::vector<uint8_t>(hello.begin(), hello.end()),
                  SecureChannel::MsgType::COMMAND);

  std::vector<uint8_t> hello_resp;
  SecureChannel::MsgType hello_type;
  if (!sc.receive_message(hello_resp, hello_type)) {
    std::cerr << "Server closed connection during handshake\n";
    return;
  }
  std::cout << std::string(hello_resp.begin(), hello_resp.end());

  // --- command loop ---
  while (true) {
    std::cout << "tsh> ";
    std::string line;
    if (!std::getline(std::cin, line) || line == "exit")
      break;
    line = trim(line);
    if (line.empty())
      continue;

    // local command — show our own id
    if (line == "controller-id") {
      std::cout << controller_id << "\n";
      continue;
    }

    // send to server
    std::vector<uint8_t> msg(line.begin(), line.end());
    if (!sc.send_message(msg, SecureChannel::MsgType::COMMAND)) {
      std::cerr << "Connection lost while sending\n";
      break;
    }

    // shell session is handled separately
    if (line == "shell" || line == "rootshell") {
      run_shell_session(sc);
      continue;
    }

    // receive response
    std::vector<uint8_t> resp;
    SecureChannel::MsgType resp_type;
    if (!sc.receive_message(resp, resp_type)) {
      std::cerr << "Connection lost waiting for response\n";
      break;
    }
    std::cout << std::string(resp.begin(), resp.end());
  }
}
