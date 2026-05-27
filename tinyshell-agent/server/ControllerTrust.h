#pragma once

#include <string>
#include <vector>
#include <cstdint>

namespace tsh {

class ControllerTrust {
public:
  static bool is_trusted(const std::string &controller_id);
  static void trust(const std::string &controller_id);
  static bool approve_interactively(const std::string &controller_id,
                                    const std::string &agent_id);
  static std::vector<std::string> list_trusted();
  static std::vector<uint8_t> controller_public_key();

  // Kept for older in-tree tests and tools that already expose revocation.
  static void revoke(const std::string &controller_id);
};

} // namespace tsh
