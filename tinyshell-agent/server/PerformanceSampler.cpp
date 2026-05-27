#include "PerformanceSampler.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace tsh {
namespace {

constexpr std::size_t kHistoryCap = 7U * 24U * 360U;
constexpr std::uint32_t kPerfMagic = 0x50534631U;

struct CpuTimes {
  std::uint64_t user = 0;
  std::uint64_t nice = 0;
  std::uint64_t system = 0;
  std::uint64_t idle = 0;
  std::uint64_t iowait = 0;
  std::uint64_t irq = 0;
  std::uint64_t softirq = 0;
  std::uint64_t steal = 0;
};

std::filesystem::path state_dir() {
  if (const char *home = std::getenv("HOME")) {
    if (*home != '\0')
      return std::filesystem::path(home) / ".tsh";
  }
  return std::filesystem::path(".tsh");
}

std::filesystem::path history_path() { return state_dir() / "perf_history.bin"; }

bool read_cpu_times(CpuTimes *times) {
  std::ifstream input("/proc/stat");
  if (!input)
    return false;
  std::string label;
  CpuTimes t;
  input >> label >> t.user >> t.nice >> t.system >> t.idle >> t.iowait >>
      t.irq >> t.softirq >> t.steal;
  if (!input || label != "cpu")
    return false;
  *times = t;
  return true;
}

std::uint64_t total_cpu(const CpuTimes &t) {
  return t.user + t.nice + t.system + t.idle + t.iowait + t.irq +
         t.softirq + t.steal;
}

float pct(std::uint64_t numerator, std::uint64_t denominator) {
  if (denominator == 0)
    return 0.0F;
  return static_cast<float>((100.0 * static_cast<double>(numerator)) /
                            static_cast<double>(denominator));
}

bool read_memory(float *mem_used_pct) {
  std::ifstream input("/proc/meminfo");
  if (!input)
    return false;
  std::string key;
  std::uint64_t value = 0;
  std::string unit;
  std::uint64_t total = 0;
  std::uint64_t available = 0;
  while (input >> key >> value >> unit) {
    if (key == "MemTotal:")
      total = value;
    else if (key == "MemAvailable:")
      available = value;
  }
  if (total == 0)
    return false;
  *mem_used_pct = pct(total > available ? total - available : 0, total);
  return true;
}

int read_thread_count() {
  std::ifstream input("/proc/self/status");
  if (!input)
    return 0;
  std::string line;
  while (std::getline(input, line)) {
    if (line.rfind("Threads:", 0) == 0) {
      std::istringstream in(line.substr(8));
      int threads = 0;
      in >> threads;
      return in ? threads : 0;
    }
  }
  return 0;
}

WorkloadClass classify(float cpu, float iowait, float mem, int threads) {
  if (cpu > 70.0F)
    return WorkloadClass::CPU_BOUND;
  if (iowait > 30.0F)
    return WorkloadClass::IO_BOUND;
  if (mem > 80.0F)
    return WorkloadClass::MEMORY_BOUND;
  if (threads > 200)
    return WorkloadClass::NETWORK_BOUND;
  return WorkloadClass::IDLE;
}

template <typename T> bool write_value(std::ofstream &out, const T &value) {
  out.write(reinterpret_cast<const char *>(&value), sizeof(T));
  return static_cast<bool>(out);
}

template <typename T> bool read_value(std::ifstream &in, T *value) {
  in.read(reinterpret_cast<char *>(value), sizeof(T));
  return static_cast<bool>(in);
}

} // namespace

PerformanceSampler::PerformanceSampler() noexcept { load_history(); }

PerformanceSampler::~PerformanceSampler() noexcept { stop(); }

void PerformanceSampler::start(ExecutionEventBus *event_bus,
                               StructuredAuditLogger *audit_logger) noexcept {
  bool expected = false;
  if (!running_.compare_exchange_strong(expected, true))
    return;
  event_bus_ = event_bus;
  audit_logger_ = audit_logger;
  thread_ = std::thread([this]() { loop(); });
}

void PerformanceSampler::stop() noexcept {
  running_.store(false);
  if (thread_.joinable())
    thread_.join();
  persist_history();
}

PerformanceSnapshot PerformanceSampler::get_snapshot() const noexcept {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return current_;
}

std::vector<PerformanceSnapshot>
PerformanceSampler::recent_snapshots(std::size_t max) const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  std::vector<PerformanceSnapshot> out;
  const std::size_t count = std::min(max, history_.size());
  out.reserve(count);
  const auto first = history_.end() - static_cast<std::ptrdiff_t>(count);
  out.insert(out.end(), first, history_.end());
  return out;
}

void PerformanceSampler::loop() noexcept {
  while (running_.load()) {
    try {
      Sample sample;
      if (collect_sample(&sample) && accept_sample(sample)) {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        add_sample_locked(sample);
      }
    } catch (const std::exception &e) {
      log(std::string("[PerformanceSampler] exception: ") + e.what());
    } catch (...) {
      log("[PerformanceSampler] unknown exception");
    }
    for (int i = 0; i < 95 && running_.load(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

bool PerformanceSampler::collect_sample(Sample *sample) noexcept {
  CpuTimes first;
  CpuTimes second;
  if (!read_cpu_times(&first)) {
    log("[PerformanceSampler] /proc/stat unavailable");
    return false;
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  if (!read_cpu_times(&second)) {
    log("[PerformanceSampler] /proc/stat unavailable");
    return false;
  }
  const std::uint64_t total_delta = total_cpu(second) - total_cpu(first);
  const std::uint64_t idle_delta =
      (second.idle + second.iowait) - (first.idle + first.iowait);
  const std::uint64_t iowait_delta = second.iowait - first.iowait;
  sample->cpu_pct = total_delta > idle_delta ? pct(total_delta - idle_delta,
                                                   total_delta)
                                             : 0.0F;
  sample->iowait_pct = pct(iowait_delta, total_delta);
  float mem = 0.0F;
  if (read_memory(&mem))
    sample->mem_used_pct = mem;
  sample->thread_count = read_thread_count();
  sample->sampled_at = std::chrono::system_clock::now();
  return true;
}

bool PerformanceSampler::accept_sample(const Sample &sample) noexcept {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  if (sample_count_ < 3)
    return true;
  const PerformanceSnapshot mean = snapshot_locked();
  const bool outlier =
      (mean.cpu_pct_avg > 1.0F && sample.cpu_pct > mean.cpu_pct_avg * 3.0F) ||
      (mean.mem_used_pct_avg > 1.0F &&
       sample.mem_used_pct > mean.mem_used_pct_avg * 3.0F) ||
      (mean.iowait_pct_avg > 1.0F &&
       sample.iowait_pct > mean.iowait_pct_avg * 3.0F);
  if (outlier) {
    log("[PerformanceSampler] outlier rejected");
    return false;
  }
  return true;
}

void PerformanceSampler::add_sample_locked(const Sample &sample) {
  rolling_[write_index_] = sample;
  write_index_ = (write_index_ + 1U) % rolling_.size();
  sample_count_ = std::min(sample_count_ + 1U, rolling_.size());
  current_ = snapshot_locked();
  history_.push_back(current_);
  while (history_.size() > kHistoryCap)
    history_.pop_front();
}

PerformanceSnapshot PerformanceSampler::snapshot_locked() const {
  PerformanceSnapshot snapshot;
  if (sample_count_ == 0)
    return snapshot;
  float cpu = 0.0F;
  float mem = 0.0F;
  float iowait = 0.0F;
  int threads = 0;
  for (std::size_t i = 0; i < sample_count_; ++i) {
    cpu += rolling_[i].cpu_pct;
    mem += rolling_[i].mem_used_pct;
    iowait += rolling_[i].iowait_pct;
    threads = rolling_[i].thread_count;
    snapshot.sampled_at = rolling_[i].sampled_at;
  }
  const float denom = static_cast<float>(sample_count_);
  snapshot.cpu_pct_avg = cpu / denom;
  snapshot.mem_used_pct_avg = mem / denom;
  snapshot.iowait_pct_avg = iowait / denom;
  snapshot.thread_count = threads;
  snapshot.workload = classify(snapshot.cpu_pct_avg, snapshot.iowait_pct_avg,
                               snapshot.mem_used_pct_avg,
                               snapshot.thread_count);
  return snapshot;
}

void PerformanceSampler::load_history() noexcept {
  std::ifstream input(history_path(), std::ios::binary);
  if (!input)
    return;
  std::uint32_t magic = 0;
  std::uint64_t count = 0;
  if (!read_value(input, &magic) || magic != kPerfMagic ||
      !read_value(input, &count)) {
    log("[PerformanceSampler] perf history corrupted");
    return;
  }
  std::deque<PerformanceSnapshot> loaded;
  for (std::uint64_t i = 0; i < count; ++i) {
    PerformanceSnapshot s;
    std::int64_t millis = 0;
    int workload = 0;
    if (!read_value(input, &s.cpu_pct_avg) ||
        !read_value(input, &s.mem_used_pct_avg) ||
        !read_value(input, &s.iowait_pct_avg) ||
        !read_value(input, &s.thread_count) || !read_value(input, &workload) ||
        !read_value(input, &millis)) {
      log("[PerformanceSampler] perf history truncated");
      return;
    }
    s.workload = static_cast<WorkloadClass>(workload);
    s.sampled_at =
        std::chrono::system_clock::time_point(std::chrono::milliseconds(millis));
    loaded.push_back(s);
    while (loaded.size() > kHistoryCap)
      loaded.pop_front();
  }
  std::unique_lock<std::shared_mutex> lock(mutex_);
  history_ = std::move(loaded);
  if (!history_.empty())
    current_ = history_.back();
}

void PerformanceSampler::persist_history() const noexcept {
  try {
    std::error_code ec;
    std::filesystem::create_directories(state_dir(), ec);
    if (ec)
      return;
    std::deque<PerformanceSnapshot> copy;
    {
      std::shared_lock<std::shared_mutex> lock(mutex_);
      copy = history_;
    }
    std::ofstream out(history_path(), std::ios::binary | std::ios::trunc);
    if (!out)
      return;
    const std::uint32_t magic = kPerfMagic;
    const std::uint64_t count = copy.size();
    if (!write_value(out, magic) || !write_value(out, count))
      return;
    for (const auto &s : copy) {
      const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(
                              s.sampled_at.time_since_epoch())
                              .count();
      const int workload = static_cast<int>(s.workload);
      if (!write_value(out, s.cpu_pct_avg) ||
          !write_value(out, s.mem_used_pct_avg) ||
          !write_value(out, s.iowait_pct_avg) ||
          !write_value(out, s.thread_count) || !write_value(out, workload) ||
          !write_value(out, millis))
        return;
    }
    out.flush();
  } catch (...) {
  }
}

void PerformanceSampler::log(const std::string &detail) const noexcept {
  if (audit_logger_)
    audit_logger_->log_event("system", "performance_sampler", detail, "info");
  else
    std::cerr << detail << "\n";
}

const char *workload_class_name(WorkloadClass workload) noexcept {
  switch (workload) {
  case WorkloadClass::CPU_BOUND:
    return "CPU_BOUND";
  case WorkloadClass::IO_BOUND:
    return "IO_BOUND";
  case WorkloadClass::MEMORY_BOUND:
    return "MEMORY_BOUND";
  case WorkloadClass::NETWORK_BOUND:
    return "NETWORK_BOUND";
  case WorkloadClass::IDLE:
    return "IDLE";
  }
  return "IDLE";
}

} // namespace tsh
