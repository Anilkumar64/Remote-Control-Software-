#include "ProcReader.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace tsh {
namespace {

bool is_numeric_name(const std::string &name) {
  return !name.empty() &&
         std::all_of(name.begin(), name.end(), [](unsigned char c) {
           return std::isdigit(c) != 0;
         });
}

std::string value_after_colon(const std::string &line) {
  const auto colon = line.find(':');
  if (colon == std::string::npos) {
    return {};
  }

  std::string value = line.substr(colon + 1U);
  const auto first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) {
    return {};
  }

  const auto last = value.find_last_not_of(" \t\r\n");
  return value.substr(first, last - first + 1U);
}

bool read_status(int pid, ProcessInfo *info) {
  std::ifstream status("/proc/" + std::to_string(pid) + "/status");
  if (!status.is_open()) {
    return false;
  }

  info->pid = pid;
  std::string line;
  while (std::getline(status, line)) {
    if (line.rfind("Name:", 0) == 0) {
      info->name = value_after_colon(line);
    } else if (line.rfind("State:", 0) == 0) {
      std::istringstream state(value_after_colon(line));
      state >> info->state;
    } else if (line.rfind("VmRSS:", 0) == 0) {
      std::istringstream rss(value_after_colon(line));
      rss >> info->rss_kb;
    }
  }

  return true;
}

std::string read_cmdline(int pid) {
  std::ifstream cmdline("/proc/" + std::to_string(pid) + "/cmdline",
                        std::ios::binary);
  if (!cmdline.is_open()) {
    return {};
  }

  std::string text((std::istreambuf_iterator<char>(cmdline)),
                   std::istreambuf_iterator<char>());
  std::replace(text.begin(), text.end(), '\0', ' ');
  std::replace(text.begin(), text.end(), '\n', ' ');
  std::replace(text.begin(), text.end(), '\r', ' ');
  if (text.size() > 200U) {
    text.resize(200U);
  }
  return text;
}

} // namespace

std::string ProcReader::read_all_processes() {
  std::error_code ec;
  if (!std::filesystem::exists("/proc", ec) ||
      !std::filesystem::is_directory("/proc", ec)) {
    return "ProcReader: /proc not available";
  }

  std::vector<ProcessInfo> processes;
  std::filesystem::directory_iterator it("/proc", ec);
  if (ec) {
    return "ProcReader: /proc not available";
  }

  for (const auto &entry : it) {
    const std::string pid_text = entry.path().filename().string();
    if (!is_numeric_name(pid_text)) {
      continue;
    }

    int pid = 0;
    try {
      pid = std::stoi(pid_text);
    } catch (...) {
      continue;
    }

    ProcessInfo info;
    if (!read_status(pid, &info)) {
      continue;
    }
    info.cmdline = read_cmdline(pid);
    processes.push_back(std::move(info));
  }

  std::sort(processes.begin(), processes.end(),
            [](const ProcessInfo &lhs, const ProcessInfo &rhs) {
              return lhs.pid < rhs.pid;
            });

  std::ostringstream out;
  out << "PID  NAME  STATE  RSS_KB  CMDLINE\n";
  for (const auto &process : processes) {
    out << process.pid << "  " << process.name << "  " << process.state << "  "
        << process.rss_kb << "  " << process.cmdline << '\n';
  }
  return out.str();
}

} // namespace tsh
