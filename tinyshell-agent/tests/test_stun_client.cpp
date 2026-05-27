#include "common/transport/StunClient.h"

#include <cstdlib>
#include <iostream>

namespace {

bool test_endpoint_helpers() {
  tsh::StunEndpoint ep;
  if (ep.valid()) {
    return false;
  }
  ep.ip = "203.0.113.10";
  ep.port = 4444;
  return ep.valid() && ep.to_string() == "203.0.113.10:4444";
}

bool test_optional_discovery() {
  const char *url = std::getenv("TSH_TEST_STUN_URL");
  if (!url || !*url) {
    return true;
  }
  tsh::StunEndpoint ep;
  return tsh::StunClient::discover(url, ep, 5000) && ep.valid();
}

} // namespace

int main() {
  if (!test_endpoint_helpers()) {
    std::cerr << "FAIL endpoint helpers\n";
    return 1;
  }
  if (!test_optional_discovery()) {
    std::cerr << "FAIL optional STUN discovery\n";
    return 1;
  }
  std::cout << "PASS test_stun_client\n";
  return 0;
}
