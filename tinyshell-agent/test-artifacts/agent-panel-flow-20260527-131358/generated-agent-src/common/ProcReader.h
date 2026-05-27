#pragma once

#include <string>

namespace tsh {

struct ProcessInfo {
  int pid = 0;
  std::string name;
  std::string state;
  long rss_kb = 0;
  std::string cmdline;
};

struct ProcessRecord {
  int pid = 0;
  std::string name;
  double cpu_usage = 0.0;
  long mem_kb = 0;
  std::string state;
  int ppid = 0;
};

class ProcReader {
public:
  static std::string read_all_processes();
};

} // namespace tsh
