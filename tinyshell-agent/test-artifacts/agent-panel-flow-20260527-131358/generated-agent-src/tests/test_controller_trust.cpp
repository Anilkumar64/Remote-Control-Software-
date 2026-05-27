#include "server/ControllerTrust.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

std::filesystem::path test_path(const std::string &name) {
  return std::filesystem::temp_directory_path() /
         ("tsh-controller-trust-" + std::to_string(static_cast<long long>(getpid())) +
          "-" + name + ".txt");
}

class ScopedTrustPath {
public:
  explicit ScopedTrustPath(const std::string &name) : path_(test_path(name)) {
    std::filesystem::remove(path_);
    setenv("TSH_TRUSTED_CONTROLLERS_PATH", path_.c_str(), 1);
  }

  ~ScopedTrustPath() {
    std::filesystem::remove(path_);
    unsetenv("TSH_TRUSTED_CONTROLLERS_PATH");
  }

  const std::filesystem::path &path() const { return path_; }

private:
  std::filesystem::path path_;
};

bool expect(bool condition, const std::string &message) {
  if (!condition) {
    std::cerr << "    " << message << '\n';
  }
  return condition;
}

std::size_t count_lines(const std::filesystem::path &path,
                        const std::string &needle) {
  std::ifstream in(path);
  std::size_t count = 0;
  std::string line;
  while (std::getline(in, line)) {
    if (line == needle) {
      ++count;
    }
  }
  return count;
}

bool test_unknown_is_false() {
  ScopedTrustPath scope("unknown");
  return expect(!tsh::ControllerTrust::is_trusted("controller-a"),
                "unknown controller was trusted");
}

bool test_trust_adds_controller() {
  ScopedTrustPath scope("adds");
  tsh::ControllerTrust::trust("controller-a");
  return expect(tsh::ControllerTrust::is_trusted("controller-a"),
                "trusted controller not found");
}

bool test_trust_does_not_duplicate() {
  ScopedTrustPath scope("duplicate");
  tsh::ControllerTrust::trust("controller-a");
  tsh::ControllerTrust::trust("controller-a");
  return expect(count_lines(scope.path(), "controller-a") == 1,
                "controller ID was duplicated");
}

bool test_list_trusted_returns_all() {
  ScopedTrustPath scope("list");
  tsh::ControllerTrust::trust("controller-a");
  tsh::ControllerTrust::trust("controller-b");
  auto ids = tsh::ControllerTrust::list_trusted();
  std::sort(ids.begin(), ids.end());
  return expect(ids == std::vector<std::string>({"controller-a", "controller-b"}),
                "trusted list mismatch");
}

bool test_concurrent_trust_is_atomic() {
  ScopedTrustPath scope("atomic");
  std::vector<std::thread> threads;
  for (int i = 0; i < 10; ++i) {
    threads.emplace_back([i] {
      tsh::ControllerTrust::trust("controller-" + std::to_string(i));
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }

  const auto ids = tsh::ControllerTrust::list_trusted();
  std::set<std::string> actual(ids.begin(), ids.end());
  bool ok = expect(actual.size() == 10, "expected 10 unique controllers");
  for (int i = 0; i < 10; ++i) {
    ok = expect(actual.count("controller-" + std::to_string(i)) == 1,
                "missing concurrent controller") &&
         ok;
  }
  return ok;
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
  failures += !run_test("unknown_controller_is_not_trusted", test_unknown_is_false);
  failures += !run_test("trust_adds_controller", test_trust_adds_controller);
  failures += !run_test("trust_does_not_duplicate", test_trust_does_not_duplicate);
  failures += !run_test("list_trusted_returns_all", test_list_trusted_returns_all);
  failures += !run_test("concurrent_trust_is_atomic", test_concurrent_trust_is_atomic);

  if (failures == 0) {
    std::cout << "ALL TESTS PASS\n";
    return 0;
  }
  std::cout << "TESTS FAIL\n";
  return 1;
}
