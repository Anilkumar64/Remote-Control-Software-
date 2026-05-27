#include "StructuredAuditLogger.h"

#include <chrono>
#include <cstdint> // FIX: size cap uses std::uintmax_t.
#include <ctime>
#include <filesystem> // FIX: check and rotate audit log size.
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace tsh {

StructuredAuditLogger::StructuredAuditLogger(const std::string &log_path)
    : log_path_(log_path) {}

void StructuredAuditLogger::log_event(const std::string &user,
                                      const std::string &action,
                                      const std::string &resource,
                                      const std::string &result) {
  if (closed_.load()) {
    return;
  }

  std::lock_guard<std::mutex> lock(write_mutex_);
  if (closed_.load()) {
    return;
  }

  std::ofstream out(log_path_, std::ios::app);
  if (!out) {
    std::cerr << "[Audit Error] Could not open audit log for writing: "
              << log_path_ << '\n';
    return;
  }

  out << "{\"ts\":\"" << current_timestamp() << "\",\"user\":\""
      << escape_json(user) << "\",\"action\":\"" << escape_json(action)
      << "\",\"resource\":\"" << escape_json(resource)
      << "\",\"result\":\"" << escape_json(result) << "\"}\n";
  out.flush();
  out.close(); // FIX: close before size-based rotation renames the file.
  rotate_if_needed_locked(); // FIX: cap audit log growth in long-running agents.
}

void StructuredAuditLogger::flush_and_close() {
  std::lock_guard<std::mutex> lock(write_mutex_);
  std::ofstream out(log_path_, std::ios::app);
  if (out) {
    out.flush();
    out.close();
  }
  closed_.store(true);
}

std::vector<std::string> StructuredAuditLogger::read_recent(
    int max_lines) const {
  if (max_lines <= 0) {
    return {};
  }

  std::ifstream in(log_path_);
  if (!in) {
    return {};
  }

  std::vector<std::string> lines;
  std::string line;
  while (std::getline(in, line)) {
    lines.push_back(line);
  }

  if (static_cast<int>(lines.size()) <= max_lines) {
    return lines;
  }

  return std::vector<std::string>(lines.end() - max_lines, lines.end());
}

void StructuredAuditLogger::rotate_if_needed_locked() {
  static constexpr std::uintmax_t kMaxAuditLogBytes = 50ULL * 1024ULL * 1024ULL; // FIX: bound audit log size without relying only on logrotate.
  std::error_code ec; // FIX: rotation must never throw from logging path.
  const std::filesystem::path path(log_path_); // FIX: use filesystem APIs for file size and rename.
  const auto size = std::filesystem::file_size(path, ec); // FIX: detect oversized audit log.
  if (ec || size <= kMaxAuditLogBytes) // FIX: keep normal logging fast and quiet.
    return;
  const std::filesystem::path rotated = path.string() + "." + current_timestamp(); // FIX: preserve old log with timestamp suffix.
  std::filesystem::rename(path, rotated, ec); // FIX: start a fresh audit log after rotation.
  if (ec) // FIX: report rotation failure without dropping the current process.
    std::cerr << "[Audit Error] Could not rotate audit log: " << ec.message() << '\n'; // FIX: operator-visible disk risk.
}

std::string StructuredAuditLogger::escape_json(const std::string &value) {
  std::ostringstream out;
  for (unsigned char c : value) {
    switch (c) {
    case '"':
      out << "\\\"";
      break;
    case '\\':
      out << "\\\\";
      break;
    case '\b':
      out << "\\b";
      break;
    case '\f':
      out << "\\f";
      break;
    case '\n':
      out << "\\n";
      break;
    case '\r':
      out << "\\r";
      break;
    case '\t':
      out << "\\t";
      break;
    default:
      if (c < 0x20) {
        out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
            << static_cast<int>(c) << std::dec << std::setfill(' ');
      } else {
        out << static_cast<char>(c);
      }
      break;
    }
  }
  return out.str();
}

std::string StructuredAuditLogger::current_timestamp() {
  const auto now = std::chrono::system_clock::now();
  const auto millis =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          now.time_since_epoch()) %
      1000;
  const std::time_t seconds = std::chrono::system_clock::to_time_t(now);

  std::tm utc{};
  {
    static std::mutex gmtime_mutex;
    std::lock_guard<std::mutex> lock(gmtime_mutex);
    const std::tm *converted = std::gmtime(&seconds);
    if (converted != nullptr) {
      utc = *converted;
    }
  }

  std::ostringstream out;
  out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S") << '.'
      << std::setw(3) << std::setfill('0') << millis.count() << 'Z';
  return out.str();
}

} // namespace tsh
