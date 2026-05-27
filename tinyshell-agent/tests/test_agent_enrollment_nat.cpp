#include "config/AgentBirthConfig.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

std::string read_file(const char *path) {
  std::ifstream in(path);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

bool contains(const std::string &haystack, const std::string &needle) {
  return haystack.find(needle) != std::string::npos;
}

bool test_birth_constants_exist() {
  return tsh::birth::STUN_SERVER_URL != nullptr &&
         tsh::birth::TURN_SERVER_URL != nullptr &&
         tsh::birth::TURN_USERNAME != nullptr &&
         tsh::birth::TURN_PASSWORD != nullptr;
}

bool test_enrollment_nat_payload_fields() {
  const std::string text = read_file("server/AgentEnrollment.h");
  return contains(text, "\\\"public_ip\\\"") &&
         contains(text, "\\\"public_tcp_port\\\"") &&
         contains(text, "\\\"public_udp_port\\\"") &&
         contains(text, "\\\"ip_address\\\"") &&
         contains(text, "\\\"stun_discovered\\\"") &&
         contains(text, "\\\"stun_server\\\"") &&
         contains(text, "\\\"turn_server\\\"") &&
         !contains(text, "\\\"ip_address\\\":\\\"unknown\\\"") &&
         contains(text, "local_ip_address_for_controller(cfg.controller_url)") &&
         contains(text, "StunClient::discover(cfg.stun_url, discovered, 5000)") &&
         contains(text, "public_tcp_port_ = tcp_port") &&
         contains(text, "stun_udp_ep_ = discovered");
}

} // namespace

int main() {
  if (!test_birth_constants_exist()) {
    std::cerr << "FAIL missing birth NAT constants\n";
    return 1;
  }
  if (!test_enrollment_nat_payload_fields()) {
    std::cerr << "FAIL missing AgentEnrollment NAT payload fields\n";
    return 1;
  }
  std::cout << "PASS test_agent_enrollment_nat\n";
  return 0;
}
