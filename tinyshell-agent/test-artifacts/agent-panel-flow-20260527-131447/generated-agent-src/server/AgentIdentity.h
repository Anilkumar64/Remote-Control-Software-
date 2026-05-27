#pragma once

#include <string>

namespace tsh {

struct AgentMetadata {
  std::string agent_id;
  std::string pairing_code;
  std::string hostname;
  std::string platform;
  std::string created_at;

  std::string agent_name;
  std::string fingerprint;
};

class AgentIdentity {
public:
  static AgentMetadata load_metadata();
  static std::string format_json(const AgentMetadata &meta);
  static void save_metadata(const AgentMetadata &meta);

  static std::string format_human(const AgentMetadata &meta);
  static std::string new_uuid();
};

} // namespace tsh
