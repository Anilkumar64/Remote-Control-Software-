#include "server/ExecutionEventBus.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

using tsh::ExecutionEvent;
using tsh::ExecutionEventBus;
using tsh::ExecutionEventType;

bool expect(bool condition, const std::string &message) {
  if (!condition) {
    std::cerr << "    " << message << '\n';
  }
  return condition;
}

ExecutionEvent event_with_command(const std::string &command) {
  ExecutionEvent event;
  event.type = ExecutionEventType::ExecutionStarted;
  event.command = command;
  return event;
}

bool test_sequences_start_at_one() {
  ExecutionEventBus bus;
  bus.publish(event_with_command("one"));
  bus.publish(event_with_command("two"));
  const auto events = bus.poll(0, std::chrono::milliseconds(1));
  return expect(events.size() == 2U, "expected two events") &&
         expect(events[0].sequence == 1U, "first sequence is not 1") &&
         expect(events[1].sequence == 2U, "second sequence is not 2");
}

bool test_poll_returns_all_published() {
  ExecutionEventBus bus;
  bus.publish(event_with_command("one"));
  bus.publish(event_with_command("two"));
  const auto events = bus.poll(0, std::chrono::milliseconds(10));
  return expect(events.size() == 2U, "poll did not return all events");
}

bool test_poll_blocks_until_publish() {
  ExecutionEventBus bus;
  std::thread publisher([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    bus.publish(event_with_command("delayed"));
  });

  const auto start = std::chrono::steady_clock::now();
  const auto events = bus.poll(0, std::chrono::milliseconds(500));
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - start);
  publisher.join();

  return expect(events.size() == 1U, "poll did not return delayed event") &&
         expect(events[0].command == "delayed", "unexpected delayed command") &&
         expect(elapsed >= std::chrono::milliseconds(40),
                "poll returned before publisher delay");
}

bool test_poll_timeout_empty() {
  ExecutionEventBus bus;
  const auto events = bus.poll(0, std::chrono::milliseconds(20));
  return expect(events.empty(), "timeout poll returned events");
}

bool test_poll_after_sequence() {
  ExecutionEventBus bus;
  bus.publish(event_with_command("one"));
  bus.publish(event_with_command("two"));
  bus.publish(event_with_command("three"));
  const auto events = bus.poll(1, std::chrono::milliseconds(10));
  return expect(events.size() == 2U, "expected two events after sequence 1") &&
         expect(events[0].sequence == 2U, "first returned sequence mismatch") &&
         expect(events[1].sequence == 3U, "second returned sequence mismatch");
}

bool test_latest_sequence() {
  ExecutionEventBus bus;
  if (!expect(bus.latest_sequence() == 0U, "initial latest is not 0")) {
    return false;
  }
  bus.publish(event_with_command("one"));
  bus.publish(event_with_command("two"));
  return expect(bus.latest_sequence() == 2U, "latest sequence is not 2");
}

bool test_thread_safety() {
  ExecutionEventBus bus;
  constexpr int kPublishers = 10;
  constexpr int kEventsPerPublisher = 100;
  constexpr int kExpected = kPublishers * kEventsPerPublisher;
  std::atomic<bool> done{false};
  std::atomic<int> poll_count{0};

  std::vector<std::thread> pollers;
  for (int i = 0; i < 2; ++i) {
    pollers.emplace_back([&] {
      uint64_t last = 0;
      while (!done.load(std::memory_order_relaxed)) {
        const auto events = bus.poll(last, std::chrono::milliseconds(20));
        if (!events.empty()) {
          last = events.back().sequence;
          poll_count.fetch_add(static_cast<int>(events.size()),
                               std::memory_order_relaxed);
        }
      }
      (void)bus.poll(last, std::chrono::milliseconds(1));
    });
  }

  std::vector<std::thread> publishers;
  for (int i = 0; i < kPublishers; ++i) {
    publishers.emplace_back([&, i] {
      for (int j = 0; j < kEventsPerPublisher; ++j) {
        bus.publish(event_with_command("cmd-" + std::to_string(i) + "-" +
                                       std::to_string(j)));
      }
    });
  }

  for (auto &publisher : publishers) {
    publisher.join();
  }
  done.store(true, std::memory_order_relaxed);
  bus.publish(event_with_command("wake"));
  for (auto &poller : pollers) {
    poller.join();
  }

  const auto events = bus.snapshot_since(0, 2000);
  std::set<uint64_t> sequences;
  for (const auto &event : events) {
    sequences.insert(event.sequence);
  }

  return expect(events.size() == static_cast<std::size_t>(kExpected + 1),
                "not all events retained") &&
         expect(sequences.size() == events.size(), "duplicate sequences") &&
         expect(bus.latest_sequence() == static_cast<uint64_t>(kExpected + 1),
                "latest sequence mismatch") &&
         expect(poll_count.load(std::memory_order_relaxed) > 0,
                "pollers did not observe any events");
}

bool test_deque_pruning() {
  ExecutionEventBus bus;
  for (int i = 0; i < 10001; ++i) {
    bus.publish(event_with_command(std::to_string(i)));
  }
  const auto events = bus.snapshot_since(0, 20000);
  return expect(events.size() == 10000U, "retained size is not 10000") &&
         expect(events.front().sequence == 2U, "oldest event was not pruned") &&
         expect(events.back().sequence == 10001U, "newest sequence mismatch") &&
         expect(bus.size() == 10000U, "bus size is not 10000");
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
  const std::vector<std::pair<std::string, std::function<bool()>>> tests = {
      {"sequences_start_at_one", test_sequences_start_at_one},
      {"poll_returns_all_published", test_poll_returns_all_published},
      {"poll_blocks_until_publish", test_poll_blocks_until_publish},
      {"poll_timeout_empty", test_poll_timeout_empty},
      {"poll_after_sequence", test_poll_after_sequence},
      {"latest_sequence", test_latest_sequence},
      {"thread_safety", test_thread_safety},
      {"deque_pruning", test_deque_pruning},
  };

  int failures = 0;
  for (const auto &test : tests) {
    if (!run_test(test.first, test.second)) {
      ++failures;
    }
  }

  if (failures == 0) {
    std::cout << "ALL TESTS PASS\n";
    return 0;
  }

  std::cout << "TESTS FAIL (" << failures << " failed)\n";
  return 1;
}
