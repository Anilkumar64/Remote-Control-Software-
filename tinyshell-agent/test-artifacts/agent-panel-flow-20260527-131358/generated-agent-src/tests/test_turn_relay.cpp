#include "common/transport/TurnRelay.h"

#include <iostream>
#include <memory>
#include <type_traits>

namespace {

bool test_interface_contract() {
  static_assert(std::is_base_of<tsh::ITransport, tsh::TurnRelay>::value,
                "TurnRelay must implement ITransport");
  static_assert(std::is_same<decltype(&tsh::TurnRelay::send),
                             bool (tsh::TurnRelay::*)(const void *, size_t)>::value,
                "TurnRelay::send signature changed");
  static_assert(std::is_same<decltype(&tsh::TurnRelay::recv),
                             bool (tsh::TurnRelay::*)(void *, size_t)>::value,
                "TurnRelay::recv signature changed");
  static_assert(std::is_same<decltype(&tsh::TurnRelay::raw_fd),
                             int (tsh::TurnRelay::*)() const>::value,
                "TurnRelay::raw_fd signature changed");
  return true;
}

bool test_config_defaults() {
  tsh::TurnRelay::Config cfg;
  return cfg.turn_url.empty() && cfg.username.empty() &&
         cfg.password.empty() && cfg.peer_ip.empty() && cfg.peer_port == 0;
}

} // namespace

int main() {
  if (!test_interface_contract()) {
    std::cerr << "FAIL interface contract\n";
    return 1;
  }
  if (!test_config_defaults()) {
    std::cerr << "FAIL config defaults\n";
    return 1;
  }
  std::cout << "PASS test_turn_relay\n";
  return 0;
}
