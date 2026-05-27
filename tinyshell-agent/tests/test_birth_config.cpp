#include "config/AgentBirthConfig.h"

#include <cstring>
#include <functional>
#include <iostream>
#include <string>

namespace {

bool expect(bool condition, const std::string &message) {
  if (!condition) {
    std::cerr << "    " << message << '\n';
  }
  return condition;
}

bool non_empty(const char *value) {
  return value != nullptr && std::strlen(value) > 0;
}

bool test_all_constants_non_empty() {
  return expect(non_empty(tsh::birth::CONTROLLER_URL), "controller URL empty") &&
         expect(non_empty(tsh::birth::ENROLLMENT_TOKEN), "token empty") &&
         expect(non_empty(tsh::birth::STUN_SERVER_URL), "STUN empty") &&
         expect(non_empty(tsh::birth::TURN_SERVER_URL), "TURN empty") &&
         expect(non_empty(tsh::birth::TURN_USERNAME), "TURN username empty") &&
         expect(non_empty(tsh::birth::TURN_PASSWORD), "TURN password empty") &&
         expect(non_empty(tsh::birth::AGENT_DISPLAY_NAME), "agent name empty");
}

bool test_controller_url_is_https() {
  const std::string url = tsh::birth::CONTROLLER_URL;
  return expect(url.rfind("https://", 0) == 0, "controller URL is not HTTPS");
}

bool test_token_length() {
  return expect(std::strlen(tsh::birth::ENROLLMENT_TOKEN) >= 16,
                "enrollment token is shorter than 16 characters");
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
  int failures = 0;
  failures += !run_test("all_birth_constants_non_empty", test_all_constants_non_empty);
  failures += !run_test("controller_url_starts_with_https", test_controller_url_is_https);
  failures += !run_test("enrollment_token_min_length", test_token_length);

  if (failures == 0) {
    std::cout << "ALL TESTS PASS\n";
    return 0;
  }
  std::cout << "TESTS FAIL\n";
  return 1;
}
