#include "ExecutionEventBus.h"
#include "HttpApi.h"
#include "Metrics.h"
#include "../config/tsh_config.h"

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <csignal>
#include <exception>
#include <iostream>
#include <mutex>

namespace {

std::atomic<bool> g_running{true};
std::condition_variable g_shutdown_cv;
std::mutex g_shutdown_mutex;

void handle_signal(int) {
  g_running.store(false);
  g_shutdown_cv.notify_all();
}

} // namespace

int main() {
  try {
    setenv("TSH_CONTROLLER_API_MODE", "1", 1);
    setenv("TSH_DISABLE_HTTP_EXEC", "1", 1);
    const auto cfg = tsh::Config::load_from_env();
    cfg.require_server_secrets();

    tsh::Metrics metrics;
    tsh::ExecutionEventBus events;
    tsh::HttpApi api(cfg.http_port, cfg.api_bind_addr, cfg.api_token, metrics,
                     &events);

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);
    std::signal(SIGPIPE, SIG_IGN);

    api.start();
    std::cout << "[TinyShell Controller API] Ready on " << cfg.api_bind_addr
              << ":" << cfg.http_port << "\n";

    std::unique_lock<std::mutex> lock(g_shutdown_mutex);
    g_shutdown_cv.wait(lock, [] { return !g_running.load(); });

    api.stop();
    std::cout << "[TinyShell Controller API] Shutdown complete\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[TinyShell Controller API] Startup failed: " << e.what()
              << "\n";
    return 1;
  }
}
