#include "SelfHealingEngine.h"

#include "../common/transport/StunClient.h"
#include "../config/AgentBirthConfig.h"
#include "../config/tsh_config.h"
#include "AgentEnrollment.h"
#include "AgentIdentity.h"
#include "HttpApi.h"
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <netdb.h>
#include <openssl/evp.h>
#include <poll.h>
#include <sstream>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

namespace tsh {
namespace {

constexpr std::size_t kHistoryCap = 1000;

std::filesystem::path state_dir() {
  if (const char *home = std::getenv("HOME")) {
    if (*home != '\0')
      return std::filesystem::path(home) / ".tsh";
  }
  return std::filesystem::path(".tsh");
}

std::filesystem::path history_path() {
  return state_dir() / "healing_history.json";
}

std::filesystem::path checksum_path() {
  return state_dir() / "config_checksum";
}

std::filesystem::path emergency_path() {
  return state_dir() / "emergency_state.json";
}

std::string iso8601_now() {
  const auto now = std::chrono::system_clock::now();
  const auto t = std::chrono::system_clock::to_time_t(now);
  std::tm tm{};
  gmtime_r(&t, &tm);
  std::ostringstream out;
  out << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
  return out.str();
}

std::string json_escape(const std::string &value) {
  std::string out;
  for (unsigned char c : value) {
    if (c == '"')
      out += "\\\"";
    else if (c == '\\')
      out += "\\\\";
    else if (c == '\n')
      out += "\\n";
    else if (c == '\r')
      out += "\\r";
    else if (c == '\t')
      out += "\\t";
    else
      out += static_cast<char>(c);
  }
  return out;
}

std::string string_field(const std::string &body, const std::string &key) {
  const std::string needle = "\"" + key + "\"";
  const auto key_pos = body.find(needle);
  if (key_pos == std::string::npos)
    return {};
  const auto colon = body.find(':', key_pos + needle.size());
  const auto quote = body.find('"', colon == std::string::npos ? key_pos : colon);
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

int int_field(const std::string &body, const std::string &key, int fallback) {
  const std::string needle = "\"" + key + "\"";
  const auto key_pos = body.find(needle);
  if (key_pos == std::string::npos)
    return fallback;
  const auto colon = body.find(':', key_pos + needle.size());
  if (colon == std::string::npos)
    return fallback;
  const auto start = body.find_first_of("-0123456789", colon + 1);
  if (start == std::string::npos)
    return fallback;
  try {
    return std::stoi(body.substr(start));
  } catch (...) {
    return fallback;
  }
}

bool bool_field(const std::string &body, const std::string &key) {
  const std::string needle = "\"" + key + "\"";
  const auto key_pos = body.find(needle);
  if (key_pos == std::string::npos)
    return false;
  const auto colon = body.find(':', key_pos + needle.size());
  if (colon == std::string::npos)
    return false;
  const auto value = body.find_first_not_of(" \t\r\n", colon + 1);
  return value != std::string::npos && body.compare(value, 4, "true") == 0;
}

std::string sha256_file(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return {};
  EVP_MD_CTX *ctx = EVP_MD_CTX_new();
  if (!ctx)
    return {};
  unsigned char digest[EVP_MAX_MD_SIZE];
  unsigned int len = 0;
  bool ok = EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) == 1;
  char buffer[4096];
  while (ok && in.good()) {
    in.read(buffer, sizeof(buffer));
    const std::streamsize got = in.gcount();
    if (got > 0) {
      ok = EVP_DigestUpdate(ctx, buffer, static_cast<std::size_t>(got)) == 1;
    }
  }
  ok = ok && EVP_DigestFinal_ex(ctx, digest, &len) == 1;
  EVP_MD_CTX_free(ctx);
  if (!ok)
    return {};
  std::ostringstream out;
  for (unsigned int i = 0; i < len; ++i)
    out << std::hex << std::setw(2) << std::setfill('0')
        << static_cast<int>(digest[i]);
  return out.str();
}

struct DirHandle {
  DIR *dir = nullptr;
  explicit DirHandle(const char *path) : dir(opendir(path)) {}
  ~DirHandle() {
    if (dir && closedir(dir) != 0)
      std::cerr << "[SelfHealingEngine] closedir failed: "
                << std::strerror(errno) << "\n";
  }
  DirHandle(const DirHandle &) = delete;
  DirHandle &operator=(const DirHandle &) = delete;
};

bool read_status(unsigned long long *rss_kb, int *threads) {
  std::ifstream input("/proc/self/status");
  if (!input)
    return false;
  std::string key;
  while (input >> key) {
    if (key == "VmRSS:") {
      unsigned long long value = 0;
      std::string unit;
      input >> value >> unit;
      if (rss_kb)
        *rss_kb = value;
    } else if (key == "Threads:") {
      int value = 0;
      input >> value;
      if (threads)
        *threads = value;
    } else {
      std::string rest;
      std::getline(input, rest);
    }
  }
  return true;
}

std::size_t count_fds() {
  DirHandle dir("/proc/self/fd");
  if (!dir.dir)
    return 0;
  std::size_t count = 0;
  while (readdir(dir.dir) != nullptr)
    ++count;
  return count > 2 ? count - 2 : count;
}

void close_deleted_fds() {
  DirHandle dir("/proc/self/fd");
  if (!dir.dir)
    return;
  const int dir_fd = dirfd(dir.dir);
  dirent *entry = nullptr;
  while ((entry = readdir(dir.dir)) != nullptr) {
    char *end = nullptr;
    const long fd = std::strtol(entry->d_name, &end, 10);
    if (!end || *end != '\0' || fd <= STDERR_FILENO || fd == dir_fd)
      continue;
    const std::string link = std::string("/proc/self/fd/") + entry->d_name;
    char target[512] = {};
    const ssize_t n = readlink(link.c_str(), target, sizeof(target) - 1);
    if (n <= 0)
      continue;
    target[n] = '\0';
    if (std::string(target).find("(deleted)") != std::string::npos)
      close(static_cast<int>(fd));
  }
}

struct CpuTimes {
  unsigned long long user = 0;
  unsigned long long nice = 0;
  unsigned long long system = 0;
  unsigned long long idle = 0;
  unsigned long long iowait = 0;
  unsigned long long irq = 0;
  unsigned long long softirq = 0;
  unsigned long long steal = 0;
};

bool read_cpu_times(CpuTimes *times) {
  std::ifstream input("/proc/stat");
  std::string label;
  CpuTimes t;
  input >> label >> t.user >> t.nice >> t.system >> t.idle >> t.iowait >>
      t.irq >> t.softirq >> t.steal;
  if (!input || label != "cpu")
    return false;
  *times = t;
  return true;
}

std::array<unsigned long long, 8> cpu_snapshot(const CpuTimes &t) {
  return {t.user, t.nice, t.system, t.idle,
          t.iowait, t.irq,  t.softirq, t.steal};
}

unsigned long long cpu_total(const std::array<unsigned long long, 8> &t) {
  unsigned long long total = 0;
  for (const auto value : t)
    total += value;
  return total;
}

unsigned long long cpu_idle(const std::array<unsigned long long, 8> &t) {
  return t[3] + t[4];
}

std::chrono::seconds emergency_backoff_delay(int attempt) {
  const int capped = std::clamp(attempt, 1, 7);
  const int seconds = capped == 7 ? 60 : (1 << (capped - 1));
  return std::chrono::seconds(seconds);
}

bool parse_https_url(const std::string &url, std::string *host,
                     std::string *port) {
  constexpr std::string_view prefix = "https://";
  if (url.rfind(std::string(prefix), 0) != 0)
    return false;
  std::string rest = url.substr(prefix.size());
  const auto slash = rest.find('/');
  std::string hostport = slash == std::string::npos ? rest : rest.substr(0, slash);
  const auto colon = hostport.rfind(':');
  if (colon == std::string::npos) {
    *host = hostport;
    *port = "443";
  } else {
    *host = hostport.substr(0, colon);
    *port = hostport.substr(colon + 1);
  }
  return !host->empty() && !port->empty();
}

std::string sockaddr_ip(const sockaddr *addr) {
  char ip[INET6_ADDRSTRLEN] = {};
  if (addr->sa_family == AF_INET) {
    const auto *in = reinterpret_cast<const sockaddr_in *>(addr);
    inet_ntop(AF_INET, &in->sin_addr, ip, sizeof(ip));
  } else if (addr->sa_family == AF_INET6) {
    const auto *in = reinterpret_cast<const sockaddr_in6 *>(addr);
    inet_ntop(AF_INET6, &in->sin6_addr, ip, sizeof(ip));
  }
  return ip;
}

bool connect_addr(const sockaddr *addr, socklen_t len, int timeout_ms) {
  const int fd = socket(addr->sa_family, SOCK_STREAM, 0);
  if (fd < 0)
    return false;
  const int flags = fcntl(fd, F_GETFL, 0);
  if (flags >= 0)
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  int rc = connect(fd, addr, len);
  if (rc == 0) {
    close(fd);
    return true;
  }
  if (errno != EINPROGRESS) {
    close(fd);
    return false;
  }
  pollfd pfd{};
  pfd.fd = fd;
  pfd.events = POLLOUT;
  rc = poll(&pfd, 1, timeout_ms);
  if (rc <= 0) {
    close(fd);
    return false;
  }
  int err = 0;
  socklen_t err_len = sizeof(err);
  const bool ok = getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) == 0 &&
                  err == 0;
  close(fd);
  return ok;
}

bool tcp_connect_check(const std::string &host, const std::string &port,
                       std::string *cached_ip, bool *used_fallback) {
  *used_fallback = false;
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo *result = nullptr;
  const int gai = getaddrinfo(host.c_str(), port.c_str(), &hints, &result);
  if (gai != 0) {
    if (cached_ip && !cached_ip->empty() && host != *cached_ip) {
      *used_fallback = true;
      return tcp_connect_check(*cached_ip, port, cached_ip, used_fallback);
    }
    return false;
  }
  bool ok = false;
  for (addrinfo *rp = result; rp != nullptr; rp = rp->ai_next) {
    if (cached_ip) {
      const auto ip = sockaddr_ip(rp->ai_addr);
      if (!ip.empty())
        *cached_ip = ip;
    }
    if (connect_addr(rp->ai_addr, rp->ai_addrlen, 2000)) {
      ok = true;
      break;
    }
  }
  freeaddrinfo(result);
  return ok;
}

bool primary_interface_rx(unsigned long long *rx) {
  std::ifstream input("/proc/net/dev");
  if (!input)
    return false;
  std::string line;
  std::getline(input, line);
  std::getline(input, line);
  while (std::getline(input, line)) {
    const auto colon = line.find(':');
    if (colon == std::string::npos)
      continue;
    std::string iface = line.substr(0, colon);
    const auto first = iface.find_first_not_of(" \t");
    if (first != std::string::npos)
      iface = iface.substr(first);
    if (iface == "lo")
      continue;
    std::istringstream fields(line.substr(colon + 1));
    fields >> *rx;
    return static_cast<bool>(fields);
  }
  return false;
}

bool is_public_routable_ipv4(const std::string &ip) {
  in_addr addr{};
  if (inet_pton(AF_INET, ip.c_str(), &addr) != 1)
    return false;
  const uint32_t host = ntohl(addr.s_addr);
  const uint8_t a = static_cast<uint8_t>((host >> 24U) & 0xffU);
  const uint8_t b = static_cast<uint8_t>((host >> 16U) & 0xffU);
  if (a == 0 || a == 10 || a == 127 || a >= 224)
    return false;
  if (a == 100 && b >= 64 && b <= 127)
    return false;
  if (a == 169 && b == 254)
    return false;
  if (a == 172 && b >= 16 && b <= 31)
    return false;
  if (a == 192 && b == 168)
    return false;
  return true;
}

int run_gzip_file(const std::string &path) {
  const char *candidates[] = {"/bin/gzip", "/usr/bin/gzip"};
  const char *gzip_path = nullptr;
  for (const char *candidate : candidates) {
    if (access(candidate, X_OK) == 0) {
      gzip_path = candidate;
      break;
    }
  }
  if (!gzip_path)
    return 127;

  const pid_t pid = fork();
  if (pid < 0)
    return -1;
  if (pid == 0) {
    char force[] = "-f";
    char *argv[] = {const_cast<char *>(gzip_path), force,
                    const_cast<char *>(path.c_str()), nullptr};
    execv(gzip_path, argv);
    _exit(127);
  }

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno == EINTR)
      continue;
    return -1;
  }
  if (WIFEXITED(status))
    return WEXITSTATUS(status);
  if (WIFSIGNALED(status))
    return 128 + WTERMSIG(status);
  return -1;
}

} // namespace

SelfHealingEngine::SelfHealingEngine() noexcept { load_history(); }

SelfHealingEngine::~SelfHealingEngine() noexcept { stop(); }

SelfHealingEngine::SelfHealingEngine(SelfHealingEngine &&other) noexcept {
  std::lock_guard<std::mutex> lock(other.mutex_);
  http_api_ = other.http_api_;
  enrollment_ = other.enrollment_;
  audit_logger_ = other.audit_logger_;
  event_bus_ = other.event_bus_;
  executable_path_ = std::move(other.executable_path_);
  executable_sha256_ = std::move(other.executable_sha256_);
  audit_log_path_ = std::move(other.audit_log_path_);
  history_ = std::move(other.history_);
  mode_.store(other.mode_.load());
}

SelfHealingEngine &
SelfHealingEngine::operator=(SelfHealingEngine &&other) noexcept {
  if (this == &other)
    return *this;
  stop();
  std::lock_guard<std::mutex> lock(other.mutex_);
  http_api_ = other.http_api_;
  enrollment_ = other.enrollment_;
  audit_logger_ = other.audit_logger_;
  event_bus_ = other.event_bus_;
  executable_path_ = std::move(other.executable_path_);
  executable_sha256_ = std::move(other.executable_sha256_);
  audit_log_path_ = std::move(other.audit_log_path_);
  history_ = std::move(other.history_);
  mode_.store(other.mode_.load());
  return *this;
}

void SelfHealingEngine::set_executable_path(const char *path) noexcept {
  executable_path_ = path ? path : "";
  executable_sha256_ =
      executable_path_.empty() ? std::string() : sha256_file(executable_path_);
}

void SelfHealingEngine::start(std::shared_ptr<HttpApi> http_api,
                              std::shared_ptr<AgentEnrollment> enrollment,
                              std::shared_ptr<StructuredAuditLogger> audit_logger,
                              std::shared_ptr<ExecutionEventBus> event_bus) noexcept {
  bool expected = false;
  if (!running_.compare_exchange_strong(expected, true))
    return;
  http_api_ = std::move(http_api);
  enrollment_ = std::move(enrollment);
  audit_logger_ = std::move(audit_logger);
  event_bus_ = std::move(event_bus);
  audit_log_path_ =
      Config::read_string("TSH_AUDIT_LOG", "/var/log/tsh/audit.log");
  if (http_api_) {
    http_api_->set_healing_history_provider(
        [this]() { return history_json(); });
  }
  thread_done_.store(false);
  worker_ = std::thread([this]() { loop(); });
}

void SelfHealingEngine::stop() noexcept {
  running_.store(false);
  if (worker_.joinable()) {
    worker_.join();
  }
	  if (http_api_)
	    http_api_->clear_healing_history_provider();
  http_api_.reset();
  enrollment_.reset();
  audit_logger_.reset();
  event_bus_.reset();
}

std::string SelfHealingEngine::history_json() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  std::ostringstream out;
  out << "[";
  bool first = true;
  for (const auto &event : history_) {
    if (!first)
      out << ',';
    first = false;
    out << "{\"event_id\":\"" << json_escape(event.event_id)
        << "\",\"iso8601_time\":\"" << json_escape(event.iso8601_time)
        << "\",\"mode_at_time\":\"" << heal_mode_name(event.mode_at_time)
        << "\",\"component\":\"" << json_escape(event.component)
        << "\",\"issue\":\"" << json_escape(event.issue)
        << "\",\"action_taken\":\"" << json_escape(event.action_taken)
        << "\",\"resolved\":" << (event.resolved ? "true" : "false")
        << ",\"attempt_number\":" << event.attempt_number << "}";
  }
  out << "]";
  return out.str();
}

void SelfHealingEngine::loop() noexcept {
  auto last_process = std::chrono::steady_clock::now() - std::chrono::seconds(5);
  auto last_network = std::chrono::steady_clock::now() - std::chrono::seconds(30);
  auto last_storage = std::chrono::steady_clock::now() - std::chrono::seconds(60);
  last_rx_change_ = std::chrono::steady_clock::now();
  check_config_integrity_once();
  while (running_.load()) {
    try {
      const auto now = std::chrono::steady_clock::now();
      if (now - last_process >= std::chrono::seconds(5)) {
        run_process_checks();
        if (mode_.load() == HealMode::HEAL && pending_component_.empty() &&
            controller_failures_ == 0 && thread_high_checks_ == 0 &&
            cpu_spike_checks_ == 0) {
          ++healthy_cycles_in_heal_;
          if (healthy_cycles_in_heal_ >= 3)
            enter_mode(HealMode::WATCH, "three_healthy_cycles");
        } else if (mode_.load() == HealMode::HEAL &&
                   !pending_component_.empty()) {
          healthy_cycles_in_heal_ = 0;
        }
        last_process = now;
      }
      if (now - last_network >= std::chrono::seconds(30)) {
        run_network_checks();
        last_network = now;
      }
      if (now - last_storage >= std::chrono::seconds(60)) {
        run_storage_checks();
        last_storage = now;
      }
      if (mode_.load() == HealMode::HEAL && !pending_component_.empty())
        heal_component(pending_component_, pending_issue_);
      if (mode_.load() == HealMode::EMERGENCY)
        run_emergency_actions();
    } catch (const std::exception &e) {
      log("self_healing_exception", e.what(), "error");
    } catch (...) {
      log("self_healing_exception", "unknown", "error");
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  thread_done_.store(true);
}

void SelfHealingEngine::run_process_checks() noexcept {
  unsigned long long rss_kb = 0;
  int threads = 0;
  const bool status_ok = read_status(&rss_kb, &threads);
  if (status_ok) {
    rss_window_.push_back(rss_kb);
    while (rss_window_.size() > 12U)
      rss_window_.pop_front();
    if (rss_window_.size() == 12U) {
      bool monotonic = true;
      for (std::size_t i = 1; i < rss_window_.size(); ++i)
        monotonic = monotonic && rss_window_[i] > rss_window_[i - 1];
      const unsigned long long growth = rss_window_.back() - rss_window_.front();
      if (monotonic && growth > 50ULL * 1024ULL) {
        pending_component_ = "HttpApi";
        pending_issue_ = "MEMORY_LEAK_SUSPECTED";
        record_event("process", pending_issue_, "transition_heal", false, 1);
        enter_mode(HealMode::HEAL, pending_issue_);
      }
    }

    const int max_threads = Config::read_int("TSH_MAX_THREADS", 512, 1, 100000);
    thread_high_checks_ = threads > max_threads ? thread_high_checks_ + 1 : 0;
    if (thread_high_checks_ >= 3) {
      pending_component_ = "ThreadPool";
      pending_issue_ = "THREAD_LEAK_SUSPECTED";
      record_event("process", pending_issue_, "transition_heal", false, 1);
      enter_mode(HealMode::HEAL, pending_issue_);
    }
  }

  struct rlimit lim {};
  if (getrlimit(RLIMIT_NOFILE, &lim) == 0 && lim.rlim_cur > 0) {
    const std::size_t fds = count_fds();
    if (fds > static_cast<std::size_t>((lim.rlim_cur * 8U) / 10U)) {
      log("FD_EXHAUSTION_WARNING", "open_fds=" + std::to_string(fds), "warn");
      close_deleted_fds();
    }
  } else {
    log("getrlimit_failed", std::strerror(errno), "error");
  }

  CpuTimes now;
  if (read_cpu_times(&now)) {
    const auto snapshot = cpu_snapshot(now);
    if (have_last_cpu_times_) {
      const unsigned long long total_delta =
          cpu_total(snapshot) - cpu_total(last_cpu_times_);
      const unsigned long long idle_delta =
          cpu_idle(snapshot) - cpu_idle(last_cpu_times_);
      const unsigned long long busy =
          total_delta > idle_delta ? total_delta - idle_delta : 0;
      const int cpu_pct =
          total_delta == 0 ? 0 : static_cast<int>((busy * 100ULL) / total_delta);
      cpu_spike_checks_ = cpu_pct > 95 ? cpu_spike_checks_ + 1 : 0;
      if (cpu_spike_checks_ >= 5) {
        log("CPU_SPIKE", "cpu_pct=" + std::to_string(cpu_pct), "warn");
        publish_security("cpu_spike", "cpu_pct=" + std::to_string(cpu_pct));
      }
    }
    last_cpu_times_ = snapshot;
    have_last_cpu_times_ = true;
  }
}

void SelfHealingEngine::run_network_checks() noexcept {
  std::string host;
  std::string port;
  if (parse_https_url(tsh::birth::CONTROLLER_URL, &host, &port)) {
    bool used_fallback = false;
    const bool ok =
        tcp_connect_check(host, port, &cached_controller_ip_, &used_fallback);
    if (used_fallback)
      log("DNS_FALLBACK_USED", cached_controller_ip_, ok ? "ok" : "failed");
    controller_failures_ = ok ? 0 : controller_failures_ + 1;
    if (!ok) {
      log("CONTROLLER_UNREACHABLE", host + ":" + port, "failed");
      if (controller_failures_ >= 3) {
        pending_component_ = "network";
        pending_issue_ = "CONTROLLER_UNREACHABLE";
        enter_mode(HealMode::HEAL, pending_issue_);
      }
    }
  }

  StunEndpoint ep;
  if (StunClient::discover(tsh::birth::STUN_SERVER_URL, ep, 3000) &&
      ep.valid()) {
    if (!is_public_routable_ipv4(ep.ip)) {
      log("STUN_UNROUTABLE_ENDPOINT", ep.to_string(), "ignored");
    } else if (last_public_ip_.empty()) {
      last_public_ip_ = ep.ip;
      if (enrollment_)
        enrollment_->update_public_endpoint(ep.ip, ep.port);
    } else if (last_public_ip_ != ep.ip) {
      last_public_ip_ = ep.ip;
      log("NAT_IP_CHANGED", ep.to_string(), "updated");
      if (enrollment_)
        enrollment_->update_public_endpoint(ep.ip, ep.port);
    } else if (enrollment_) {
      enrollment_->update_public_endpoint(ep.ip, ep.port);
    }
  }

  if (!std::string(tsh::birth::CONTROLLER_CERT_SHA256).empty() && enrollment_) {
    const auto last = enrollment_->last_successful_enrollment();
    if (last.time_since_epoch().count() > 0) {
      const int warn_days = Config::read_int("TSH_CERT_WARN_DAYS", 30, 1, 3650);
      const auto age = std::chrono::system_clock::now() - last;
      if (age > std::chrono::hours(24 * warn_days)) {
        log("TLS_CERT_MAY_EXPIRE", "enrollment_age_days>" + std::to_string(warn_days),
            "warn");
        publish_security("tls_cert_may_expire", "controller cert pin age warning");
      }
    }
  }

  unsigned long long rx = 0;
  if (primary_interface_rx(&rx)) {
    if (last_primary_rx_ == 0 || rx > last_primary_rx_) {
      last_primary_rx_ = rx;
      last_rx_change_ = std::chrono::steady_clock::now();
    } else if (std::chrono::steady_clock::now() - last_rx_change_ >
               std::chrono::seconds(60)) {
      log("NETWORK_INTERFACE_STALL", "rx_bytes_not_increasing", "warn");
    }
  }
}

void SelfHealingEngine::run_storage_checks() noexcept {
  struct stat st {};
  if (!audit_log_path_.empty() && stat(audit_log_path_.c_str(), &st) == 0) {
    const long long max_mb =
        Config::read_int("TSH_MAX_AUDIT_LOG_MB", 500, 1, 1024 * 1024);
    if (st.st_size > max_mb * 1024LL * 1024LL) {
      const std::string rotated = audit_log_path_ + "." + iso8601_now();
      if (rename(audit_log_path_.c_str(), rotated.c_str()) == 0) {
        const int rc = run_gzip_file(rotated);
        if (rc != 0)
          log("AUDIT_LOG_COMPRESS_FAILED",
              "gzip_rc=" + std::to_string(rc), "error");
        else
          log("AUDIT_LOG_COMPRESSED", rotated + ".gz", "ok");
      } else {
        log("AUDIT_LOG_ROTATE_FAILED", std::strerror(errno), "error");
      }
    }
  } else if (!audit_log_path_.empty() && errno != ENOENT) {
    log("audit_log_stat_failed", std::strerror(errno), "error");
  }

  struct statvfs vfs {};
  if (statvfs("/var/log/tsh/", &vfs) == 0) {
    const unsigned long long bs = vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize;
    const unsigned long long free_bytes =
        static_cast<unsigned long long>(vfs.f_bavail) * bs;
    if (free_bytes < 100ULL * 1024ULL * 1024ULL)
      logging_paused_.store(true);
    else if (free_bytes > 200ULL * 1024ULL * 1024ULL)
      logging_paused_.store(false);
  } else {
    log("statvfs_failed", std::strerror(errno), "error");
  }
}

void SelfHealingEngine::check_config_integrity_once() noexcept {
  if (checked_config_integrity_)
    return;
  checked_config_integrity_ = true;
  const std::filesystem::path conf("/etc/tsh/agent.conf");
  if (!std::filesystem::exists(conf))
    return;
  const std::string current = sha256_file(conf);
  std::ifstream stored_in(checksum_path());
  std::string stored;
  std::getline(stored_in, stored);
  if (!stored.empty() && current != stored) {
    log("CONFIG_CHECKSUM_MISMATCH", conf.string(), "warn");
    const auto backup = state_dir() / "agent.conf.bak";
    if (std::filesystem::exists(backup)) {
      std::error_code ec;
      std::filesystem::copy_file(backup, conf,
                                 std::filesystem::copy_options::overwrite_existing,
                                 ec);
      log("CONFIG_RESTORED", backup.string(), ec ? "failed" : "ok");
    }
  }
  std::error_code ec;
  std::filesystem::create_directories(state_dir(), ec);
  std::ofstream out(checksum_path(), std::ios::trunc);
  if (out)
    out << current << '\n';
}

void SelfHealingEngine::enter_mode(HealMode next,
                                   const std::string &reason) noexcept {
  const HealMode previous = mode_.exchange(next);
  if (previous == next)
    return;
  log("HEAL_MODE_TRANSITION",
      std::string(heal_mode_name(previous)) + "->" + heal_mode_name(next) +
          " " + iso8601_now() + " " + reason,
      "ok");
}

void SelfHealingEngine::record_event(const std::string &component,
                                     const std::string &issue,
                                     const std::string &action, bool resolved,
                                     int attempt) noexcept {
  HealingEvent event;
  event.event_id = AgentIdentity::new_uuid();
  event.iso8601_time = iso8601_now();
  event.mode_at_time = mode_.load();
  event.component = component;
  event.issue = issue;
  event.action_taken = action;
  event.resolved = resolved;
  event.attempt_number = attempt;
  if (enrollment_) {
    std::ostringstream json;
    json << "{\"event_id\":\"" << event.event_id << "\",\"time\":\""
         << event.iso8601_time << "\",\"component\":\"" << component
         << "\",\"issue\":\"" << issue << "\",\"action\":\"" << action
         << "\",\"resolved\":" << (resolved ? "true" : "false")
         << ",\"attempt\":" << attempt << "}";
    enrollment_->record_healing_event(json.str());
  }
  std::lock_guard<std::mutex> lock(mutex_);
  history_.push_back(std::move(event));
  while (history_.size() > kHistoryCap)
    history_.pop_front();
  persist_history_locked();
}

void SelfHealingEngine::publish_security(const std::string &state,
                                         const std::string &detail) noexcept {
  if (!event_bus_)
    return;
  ExecutionEvent event;
  event.type = ExecutionEventType::SecurityViolation;
  event.user = "system";
  event.state = state;
  event.detail = detail;
  event.result = "warn";
  event_bus_->publish(std::move(event));
}

void SelfHealingEngine::heal_component(const std::string &component,
                                       const std::string &issue) noexcept {
  const std::string key = component + ":" + issue;
  const int attempt = ++failed_heal_attempts_[key];
  bool ok = false;
  if (issue == "MEMORY_LEAK_SUSPECTED" && http_api_) {
    http_api_->pause_new_connections();
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (http_api_->active_connection_count() > 0 &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    http_api_->stop();
    try {
      http_api_->start();
      http_api_->resume_connections();
      ok = true;
    } catch (const std::exception &e) {
      log("COMPONENT_RESTART_FAILED", e.what(), "error");
    }
    log("COMPONENT_RESTARTED", component + " reason=" + issue, ok ? "ok" : "failed");
  } else if (issue == "CONTROLLER_UNREACHABLE" && enrollment_) {
    int backoffs[] = {1, 2, 4, 8, 16, 30, 30, 30};
    for (int delay : backoffs) {
      if (!running_.load())
        break;
      std::this_thread::sleep_for(std::chrono::seconds(delay));
      if (enrollment_->force_reconnect()) {
        ok = true;
        log("NETWORK_HEALED", "force_reconnect", "ok");
        break;
      }
    }
    if (!ok) {
      bool fallback = false;
      std::string host;
      std::string port;
      if (parse_https_url(tsh::birth::CONTROLLER_URL, &host, &port) &&
          !tcp_connect_check(host, port, &cached_controller_ip_, &fallback)) {
        if (enrollment_)
          enrollment_->set_offline_mode(true);
        log("GRACEFUL_OFFLINE_MODE_ENTERED", "direct_tcp_failed", "offline");
      }
    }
  } else {
    ok = true;
  }
  record_event(component, issue, ok ? "healed" : "heal_failed", ok, attempt);
  if (ok) {
    failed_heal_attempts_[key] = 0;
    pending_component_.clear();
    pending_issue_.clear();
    healthy_cycles_in_heal_ = 0;
  } else if (attempt >= 3) {
    enter_mode(HealMode::EMERGENCY, "three_failed_heals:" + key);
  }
}

void SelfHealingEngine::run_emergency_actions() noexcept {
  const auto now = std::chrono::steady_clock::now();
  if (next_emergency_action_ != std::chrono::steady_clock::time_point{} &&
      now < next_emergency_action_) {
    return;
  }

  ++emergency_attempts_;
  record_event("agent", "EMERGENCY", "stop_noncritical_http_api", false,
               emergency_attempts_);
  if (http_api_)
    http_api_->stop();
  bool restarted = false;
  if (http_api_) {
    try {
      http_api_->start();
      restarted = true;
    } catch (const std::exception &e) {
      log("EMERGENCY_HTTP_RESTART_FAILED", e.what(), "error");
    }
  }
  if (restarted) {
    emergency_attempts_ = 0;
    next_emergency_action_ = {};
    record_event("HttpApi", "EMERGENCY", "restart_component", true, 1);
    enter_mode(HealMode::WATCH, "emergency_component_restart_succeeded");
    return;
  }

  std::error_code ec;
  std::filesystem::create_directories(state_dir(), ec);
  std::ofstream out(emergency_path(), std::ios::trunc);
  if (out) {
    out << "{\"mode\":\"" << heal_mode_name(mode_.load())
        << "\",\"healing_event_count\":" << history_.size()
        << ",\"timestamp\":\"" << iso8601_now() << "\"}";
    out.flush();
  }
	  if (!executable_path_.empty()) {
	    const std::string current_hash = sha256_file(executable_path_);
    if (current_hash.empty() || current_hash != executable_sha256_) {
      log("EMERGENCY_RESTART_REFUSED", "binary_integrity_mismatch", "error");
    } else {
      char *argv[] = {const_cast<char *>(executable_path_.c_str()), nullptr};
      execv(executable_path_.c_str(), argv);
    }
  }
  const auto delay = emergency_backoff_delay(emergency_attempts_);
  next_emergency_action_ = std::chrono::steady_clock::now() + delay;
  log("EMERGENCY_RESTART_FAILED",
      std::string(std::strerror(errno)) +
          " retry_in_sec=" + std::to_string(delay.count()),
      "error");
  enter_mode(HealMode::WATCH, "execv_failed");
}

void SelfHealingEngine::persist_history_locked() const noexcept {
  std::error_code ec;
  std::filesystem::create_directories(state_dir(), ec);
  if (ec)
    return;
  std::ofstream out(history_path(), std::ios::trunc);
  if (!out)
    return;
  out << "[";
  bool first = true;
  for (const auto &event : history_) {
    if (!first)
      out << ',';
    first = false;
    out << "{\"event_id\":\"" << json_escape(event.event_id)
        << "\",\"iso8601_time\":\"" << json_escape(event.iso8601_time)
        << "\",\"mode_at_time\":\"" << heal_mode_name(event.mode_at_time)
        << "\",\"component\":\"" << json_escape(event.component)
        << "\",\"issue\":\"" << json_escape(event.issue)
        << "\",\"action_taken\":\"" << json_escape(event.action_taken)
        << "\",\"resolved\":" << (event.resolved ? "true" : "false")
        << ",\"attempt_number\":" << event.attempt_number << "}";
  }
  out << "]";
}

void SelfHealingEngine::load_history() noexcept {
  std::ifstream in(history_path());
  if (!in)
    return;
  std::string body((std::istreambuf_iterator<char>(in)),
                   std::istreambuf_iterator<char>());
  const auto first = body.find_first_not_of(" \t\r\n");
  const auto last = body.find_last_not_of(" \t\r\n");
  if (first == std::string::npos || body[first] != '[' || body[last] != ']')
    return;
  std::deque<HealingEvent> loaded;
  std::size_t pos = 0;
  bool valid = true;
  while ((pos = body.find('{', pos)) != std::string::npos) {
    const auto end = body.find('}', pos);
    if (end == std::string::npos) {
      valid = false;
      break;
    }
    const std::string obj = body.substr(pos, end - pos + 1);
    HealingEvent event;
    event.event_id = string_field(obj, "event_id");
    event.iso8601_time = string_field(obj, "iso8601_time");
    const std::string mode = string_field(obj, "mode_at_time");
    event.mode_at_time = mode == "HEAL"       ? HealMode::HEAL
                         : mode == "EMERGENCY" ? HealMode::EMERGENCY
                                                : HealMode::WATCH;
    event.component = string_field(obj, "component");
    event.issue = string_field(obj, "issue");
    event.action_taken = string_field(obj, "action_taken");
    event.resolved = bool_field(obj, "resolved");
    event.attempt_number = int_field(obj, "attempt_number", 0);
    if (!event.event_id.empty())
      loaded.push_back(std::move(event));
    while (loaded.size() > kHistoryCap)
      loaded.pop_front();
    pos = end + 1;
  }
  if (!valid)
    loaded.clear();
  std::lock_guard<std::mutex> lock(mutex_);
  history_ = std::move(loaded);
}

void SelfHealingEngine::log(const std::string &action,
                            const std::string &detail,
                            const std::string &result) const noexcept {
  if (logging_paused_.load() && result != "error")
    return;
  if (audit_logger_)
    audit_logger_->log_event("system", action, detail, result);
  else
    std::cerr << "[SelfHealingEngine] " << action << " " << detail << " "
              << result << "\n";
}

const char *heal_mode_name(HealMode mode) noexcept {
  switch (mode) {
  case HealMode::WATCH:
    return "WATCH";
  case HealMode::HEAL:
    return "HEAL";
  case HealMode::EMERGENCY:
    return "EMERGENCY";
  }
  return "WATCH";
}

} // namespace tsh
