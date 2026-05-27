#pragma once

#include "ExecutionTimeout.h"
#include "Pipeline.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <exception>
#include <functional>
#include <future>
#include <csignal>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace tsh {

class ExecutionGuard {
public:
  static std::string execute_with_timeout(std::chrono::milliseconds timeout,
                                          std::function<ExecutionResult(
                                              std::shared_ptr<std::atomic<pid_t>>)>
                                              task) {
    try {
      auto child_pid = std::make_shared<std::atomic<pid_t>>(-1);
      auto future = std::async(std::launch::async,
                               [task = std::move(task), child_pid]() {
        try {
          return task(child_pid);
        } catch (const std::exception &ex) {
          return ExecutionResult{std::string("Command error: ") + ex.what(),
                                 -1};
        } catch (...) {
          return ExecutionResult{"Command error: unknown exception", -1};
        }
      });

      if (future.wait_for(timeout) == std::future_status::ready) {
        try {
          return future.get().output;
        } catch (const std::exception &ex) {
          return std::string("Command error: ") + ex.what();
        } catch (...) {
          return std::string("Command error: unknown exception");
        }
      }

      const pid_t pid = child_pid->load(std::memory_order_acquire);
      bool killed = false;
      if (pid > 0) {
        if (::kill(pid, SIGTERM) == 0 || errno == ESRCH)
          killed = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        if (::kill(pid, 0) == 0)
          (void)::kill(pid, SIGKILL);
        int status = 0;
        (void)::waitpid(pid, &status, WNOHANG);
      }

      try {
        std::thread([future = std::move(future)]() mutable {
          try {
            (void)future.get();
          } catch (...) {
          }
        })
            .detach();
      } catch (const std::exception &ex) {
        return std::string("Command error: ") + ex.what();
      } catch (...) {
        return std::string("Command error: unknown exception");
      }
      return "Command timed out and process " +
             std::string(killed ? "killed" : "not started") + " after " +
             std::to_string(timeout.count()) + "ms";
    } catch (const std::exception &ex) {
      return std::string("Command error: ") + ex.what();
    } catch (...) {
      return std::string("Command error: unknown exception");
    }
  }

  static std::string execute_with_timeout(std::chrono::milliseconds timeout,
                                          std::function<std::string()> task) {
    return execute_with_timeout(
        timeout, [task = std::move(task)](
                     std::shared_ptr<std::atomic<pid_t>>) -> ExecutionResult {
          return {task(), -1};
        });
  }
};

} // namespace tsh
