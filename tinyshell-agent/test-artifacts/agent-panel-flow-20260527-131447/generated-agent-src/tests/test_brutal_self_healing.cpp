#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#define private public
#include "server/SelfHealingEngine.h"
#undef private

#include "server/AgentEnrollment.h" // FIX: real enrollment verifies healing events enter pending sync.
#include "server/Metrics.h" // FIX: AgentEnrollment construction needs runtime metrics.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <unistd.h>
#include <vector>

namespace {

struct SavedEnv {
  std::string name;
  bool had_value = false;
  std::string value;
};

class ScopedHome {
public:
  explicit ScopedHome(const std::string &name) {
    path_ = std::filesystem::temp_directory_path() /
            ("tsh-brutal-healing-" +
             std::to_string(static_cast<long long>(getpid())) + "-" + name);
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
    std::filesystem::create_directories(path_, ec);
    set("HOME", path_.string());
    set("TSH_IDENTITY_PATH", (path_ / "identity.json").string());
    set("TSH_AUDIT_LOG", (path_ / "audit.log").string());
  }

  ~ScopedHome() {
    for (auto it = saved_.rbegin(); it != saved_.rend(); ++it) {
      if (it->had_value)
        setenv(it->name.c_str(), it->value.c_str(), 1);
      else
        unsetenv(it->name.c_str());
    }
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }

  const std::filesystem::path &path() const { return path_; }

private:
  void set(const std::string &name, const std::string &value) {
    const char *old = std::getenv(name.c_str());
    saved_.push_back({name, old != nullptr, old ? std::string(old) : ""});
    setenv(name.c_str(), value.c_str(), 1);
  }

  std::filesystem::path path_;
  std::vector<SavedEnv> saved_;
};

std::string read_file(const std::filesystem::path &path) {
  std::ifstream in(path);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

bool contains(const std::string &haystack, const std::string &needle) {
  return haystack.find(needle) != std::string::npos;
}

std::size_t occurrences(const std::string &haystack,
                        const std::string &needle) {
  std::size_t count = 0;
  std::size_t pos = 0;
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

bool expect(bool condition, const std::string &message) {
  if (!condition)
    std::cerr << "    " << message << '\n';
  return condition;
}

bool test_records_and_reloads_history() {
  ScopedHome home("persist");
  {
    tsh::SelfHealingEngine engine;
    engine.record_event("process", "THREAD_LEAK_SUSPECTED",
                        "transition_heal", false, 1);
    const std::string json = engine.history_json();
    if (!expect(contains(json, "THREAD_LEAK_SUSPECTED"),
                "history_json did not include recorded issue"))
      return false;
  }

  tsh::SelfHealingEngine reloaded;
  const std::string reloaded_json = reloaded.history_json();
  return expect(contains(reloaded_json, "THREAD_LEAK_SUSPECTED"),
                "history was not reloaded from HOME/.tsh");
}

bool test_history_cap_is_enforced() {
  ScopedHome home("cap");
  tsh::SelfHealingEngine engine;
  for (int i = 0; i < 1005; ++i) {
    engine.record_event("cap", "CAP_" + std::to_string(i), "record", true,
                        i + 1);
  }
  const std::string json = engine.history_json();
  return expect(occurrences(json, "\"event_id\"") == 1000U,
                "history did not cap at 1000 events") &&
         expect(!contains(json, "CAP_0"), "oldest event was not evicted") &&
         expect(contains(json, "CAP_1004"), "newest event was missing");
}

bool test_unknown_component_heal_records_success() {
  ScopedHome home("heal");
  tsh::SelfHealingEngine engine;
  engine.pending_component_ = "Synthetic";
  engine.pending_issue_ = "NOOP";

  engine.heal_component("Synthetic", "NOOP");
  const std::string json = engine.history_json();
  return expect(engine.pending_component_.empty(),
                "pending component was not cleared") &&
         expect(engine.pending_issue_.empty(), "pending issue was not cleared") &&
         expect(contains(json, "\"component\":\"Synthetic\""),
                "heal event component missing") &&
         expect(contains(json, "\"action_taken\":\"healed\""),
                "heal event was not marked healed") &&
         expect(contains(json, "\"resolved\":true"),
                "heal event was not marked resolved");
}

bool test_emergency_action_persists_state_without_exec() {
  ScopedHome home("emergency");
  tsh::SelfHealingEngine engine;
  engine.enter_mode(tsh::HealMode::EMERGENCY, "test");
  engine.run_emergency_actions();

  const std::string state =
      read_file(home.path() / ".tsh" / "emergency_state.json");
  const std::string history = engine.history_json();
  return expect(contains(state, "\"mode\":\"EMERGENCY\""),
                "emergency state did not capture emergency mode") &&
         expect(contains(state, "\"healing_event_count\""),
                "emergency state did not include event count") &&
         expect(contains(history, "stop_noncritical_http_api"),
                "emergency action did not record stop action") &&
         expect(engine.mode_.load() == tsh::HealMode::WATCH,
                "engine did not leave emergency mode after failed exec path");
}

bool test_mode_names_are_stable() {
  return expect(std::string(tsh::heal_mode_name(tsh::HealMode::WATCH)) ==
                    "WATCH",
                "WATCH name changed") &&
         expect(std::string(tsh::heal_mode_name(tsh::HealMode::HEAL)) ==
                    "HEAL",
                "HEAL name changed") &&
         expect(std::string(tsh::heal_mode_name(tsh::HealMode::EMERGENCY)) ==
                    "EMERGENCY",
                "EMERGENCY name changed");
}

bool test_process_check_triggers_heal_and_records_to_history() {
  ScopedHome home("proc_heal"); // FIX: isolate process-trigger history and pending files.
  setenv("TSH_MAX_THREADS", "1", 1); // FIX: force the real thread pressure trigger path.
  std::atomic<bool> keep_thread{true}; // FIX: create real thread pressure above the clamped limit.
  std::thread extra_thread([&keep_thread]() { // FIX: make /proc/self/status report more than one thread.
    while (keep_thread.load()) // FIX: keep pressure alive during process checks.
      std::this_thread::sleep_for(std::chrono::milliseconds(10)); // FIX: avoid busy-waiting in the test.
  });
  tsh::SelfHealingEngine engine; // FIX: use real engine internals, not a synthetic event.
  for (int i = 0; i < 5; ++i) // FIX: run enough consecutive checks to cross threshold.
    engine.run_process_checks(); // FIX: exercises run_process_checks -> enter_mode(HEAL).
  keep_thread.store(false); // FIX: release temporary thread pressure after checks.
  if (extra_thread.joinable()) // FIX: do not leave a test helper thread running.
    extra_thread.join(); // FIX: clean up before assertions finish.
  unsetenv("TSH_MAX_THREADS"); // FIX: avoid leaking thread limit into other tests.
  const std::string json = engine.history_json(); // FIX: inspect persisted trigger evidence.
  return expect(engine.mode_.load() == tsh::HealMode::HEAL ||
                    contains(json, "THREAD_LEAK_SUSPECTED"),
                "process check did not trigger HEAL mode or history");
}

bool test_heal_event_reaches_enrollment_pending_sync() {
  ScopedHome home("heal_sync"); // FIX: isolate enrollment pending sync file.
  tsh::Metrics metrics; // FIX: construct a real AgentEnrollment without starting network I/O.
  auto enrollment = std::make_shared<tsh::AgentEnrollment>(metrics); // FIX: record_event should call this sink.
  tsh::SelfHealingEngine engine; // FIX: use real record_event implementation.
  engine.enrollment_ = enrollment; // FIX: wire the real enrollment pointer as Server.cpp does.
  engine.record_event("ThreadPool", "THREAD_LEAK_SUSPECTED",
                      "transition_heal", false, 1); // FIX: exercises record_event -> record_healing_event.
  const std::string json = engine.history_json(); // FIX: history must still record the event.
  const std::string pending =
      read_file(home.path() / ".tsh" / "pending_sync.json"); // FIX: pending sync proves controller-visible event.
  return expect(contains(json, "THREAD_LEAK_SUSPECTED"),
                "healing event not in history after record_event") &&
         expect(contains(pending, "\"healing_events\":1"),
                "enrollment pending sync did not count healing event") &&
         expect(contains(pending, "THREAD_LEAK_SUSPECTED"),
                "enrollment pending sync did not include healing issue");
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
  failures +=
      !run_test("records_and_reloads_history", test_records_and_reloads_history);
  failures += !run_test("history_cap_is_enforced", test_history_cap_is_enforced);
  failures += !run_test("unknown_component_heal_records_success",
                        test_unknown_component_heal_records_success);
  failures += !run_test("emergency_action_persists_state_without_exec",
                        test_emergency_action_persists_state_without_exec);
  failures += !run_test("mode_names_are_stable", test_mode_names_are_stable);
  failures += !run_test("process_check_triggers_heal_and_records_to_history",
                        test_process_check_triggers_heal_and_records_to_history);
  failures += !run_test("heal_event_reaches_enrollment_pending_sync",
                        test_heal_event_reaches_enrollment_pending_sync);

  if (failures == 0) {
    std::cout << "ALL TESTS PASS\n";
    return 0;
  }
  std::cout << "TESTS FAIL (" << failures << " failed)\n";
  return 1;
}
