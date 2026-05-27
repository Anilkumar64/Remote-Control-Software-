#pragma once

#include <stdexcept>
#include <string>

namespace tsh {

struct ExecutionTimeoutError : public std::runtime_error {
  explicit ExecutionTimeoutError(const std::string &message)
      : std::runtime_error(message) {}
};

} // namespace tsh
