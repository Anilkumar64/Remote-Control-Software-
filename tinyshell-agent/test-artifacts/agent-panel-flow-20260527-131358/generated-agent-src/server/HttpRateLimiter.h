#pragma once

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace tsh {

class HttpRateLimiter {
public:
  bool allow(const std::vector<std::string> &keys, int rpm) {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(mutex_);
    prune_locked(now);
    for (const auto &key : keys) {
      if (!refill_locked(key, rpm, now))
        return false;
    }
    for (const auto &key : keys)
      buckets_[key].tokens -= 1.0;
    return true;
  }

private:
  struct Bucket {
    double tokens = 0.0;
    std::chrono::steady_clock::time_point last;
  };

  bool refill_locked(const std::string &key, int rpm,
                     std::chrono::steady_clock::time_point now) {
    auto &bucket = buckets_[key];
    if (bucket.last.time_since_epoch().count() == 0) {
      bucket.tokens = rpm;
      bucket.last = now;
    }
    const double elapsed =
        std::chrono::duration<double>(now - bucket.last).count();
    bucket.last = now;
    bucket.tokens = std::min<double>(
        rpm, bucket.tokens + elapsed * static_cast<double>(rpm) / 60.0);
    return bucket.tokens >= 1.0;
  }

  void prune_locked(std::chrono::steady_clock::time_point now) {
    constexpr auto kIdleTtl = std::chrono::minutes(10);
    constexpr std::size_t kMaxBuckets = 8192;
    for (auto it = buckets_.begin(); it != buckets_.end();) {
      if (now - it->second.last > kIdleTtl)
        it = buckets_.erase(it);
      else
        ++it;
    }
    while (buckets_.size() >= kMaxBuckets) {
      auto oldest = buckets_.begin();
      for (auto it = buckets_.begin(); it != buckets_.end(); ++it) {
        if (it->second.last < oldest->second.last)
          oldest = it;
      }
      buckets_.erase(oldest);
    }
  }

  std::mutex mutex_;
  std::unordered_map<std::string, Bucket> buckets_;
};

} // namespace tsh
