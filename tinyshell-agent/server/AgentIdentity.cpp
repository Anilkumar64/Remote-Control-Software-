#include "AgentIdentity.h"

#include "../config/tsh_config.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <sstream>
#include <stdexcept>
#include <sys/utsname.h>
#include <unistd.h>
#include <vector>

namespace tsh {
namespace {

std::mutex &identity_mutex() {
  static std::mutex mutex;
  return mutex;
}

std::filesystem::path identity_path() {
  return Config::read_string("TSH_IDENTITY_PATH",
                             "/etc/tsh/agent_identity.json");
}

void random_bytes(unsigned char *buffer, int length) {
  if (RAND_bytes(buffer, length) != 1) {
    throw std::runtime_error("RAND_bytes failed");
  }
}

std::string json_escape(const std::string &value) {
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

bool parse_json_string_value(const std::string &body, std::size_t *pos,
                             std::string *out) {
  if (*pos >= body.size() || body[*pos] != '"') {
    return false;
  }
  ++(*pos);
  out->clear();

  while (*pos < body.size()) {
    const char c = body[*pos];
    ++(*pos);
    if (c == '"') {
      return true;
    }
    if (c != '\\') {
      out->push_back(c);
      continue;
    }
    if (*pos >= body.size()) {
      return false;
    }
    const char escaped = body[*pos];
    ++(*pos);
    switch (escaped) {
    case '"':
      out->push_back('"');
      break;
    case '\\':
      out->push_back('\\');
      break;
    case '/':
      out->push_back('/');
      break;
    case 'b':
      out->push_back('\b');
      break;
    case 'f':
      out->push_back('\f');
      break;
    case 'n':
      out->push_back('\n');
      break;
    case 'r':
      out->push_back('\r');
      break;
    case 't':
      out->push_back('\t');
      break;
    case 'u':
      if (*pos + 4 > body.size()) {
        return false;
      }
      *pos += 4;
      out->push_back('?');
      break;
    default:
      return false;
    }
  }
  return false;
}

std::string json_field(const std::string &body, const std::string &key) {
  const std::string needle = "\"" + key + "\"";
  const std::size_t key_pos = body.find(needle);
  if (key_pos == std::string::npos) {
    return {};
  }
  std::size_t colon = body.find(':', key_pos + needle.size());
  if (colon == std::string::npos) {
    return {};
  }
  ++colon;
  while (colon < body.size() &&
         (body[colon] == ' ' || body[colon] == '\t' ||
          body[colon] == '\r' || body[colon] == '\n')) {
    ++colon;
  }

  std::string value;
  if (!parse_json_string_value(body, &colon, &value)) {
    return {};
  }
  return value;
}

AgentMetadata parse_metadata(const std::string &body) {
  AgentMetadata meta;
  meta.agent_id = json_field(body, "agent_id");
  meta.pairing_code = json_field(body, "pairing_code");
  meta.hostname = json_field(body, "hostname");
  meta.platform = json_field(body, "platform");
  meta.created_at = json_field(body, "created_at");
  meta.agent_name = json_field(body, "agent_name");
  meta.fingerprint = json_field(body, "fingerprint");
  return meta;
}

bool has_required_fields(const AgentMetadata &meta) {
  return !meta.agent_id.empty() && !meta.pairing_code.empty() &&
         !meta.hostname.empty() && !meta.platform.empty() &&
         !meta.created_at.empty();
}

std::string hostname() {
  char buffer[256] = {};
  if (gethostname(buffer, sizeof(buffer) - 1) == 0) {
    return buffer;
  }
  return "unknown";
}

std::string platform() {
  utsname info{};
  if (uname(&info) == 0) {
    return std::string(info.sysname) + " " + info.release;
  }
  return "unknown";
}

std::string iso8601_now() {
  const auto now = std::chrono::system_clock::now();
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
  out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
  return out.str();
}

std::string generate_uuid_v4() {
  unsigned char bytes[16] = {};
  random_bytes(bytes, sizeof(bytes));
  bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0F) | 0x40);
  bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3F) | 0x80);

  std::ostringstream out;
  out << std::hex << std::setfill('0') << std::nouppercase;
  for (int i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) {
      out << '-';
    }
    out << std::setw(2) << static_cast<int>(bytes[i]);
  }
  return out.str();
}

std::string generate_pairing_code() {
  static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  unsigned char bytes[8] = {};
  random_bytes(bytes, sizeof(bytes));

  std::string code;
  code.reserve(8);
  for (unsigned char byte : bytes) {
    code.push_back(kAlphabet[byte % 36]);
  }
  return code;
}

std::string sha256_hex(const std::string &value) {
  unsigned char digest[EVP_MAX_MD_SIZE] = {};
  unsigned int digest_len = 0;
  if (EVP_Digest(reinterpret_cast<const unsigned char *>(value.data()),
                 value.size(), digest, &digest_len, EVP_sha256(), nullptr) !=
      1) {
    return {};
  }

  std::ostringstream out;
  out << std::hex << std::setfill('0');
  for (unsigned int i = 0; i < digest_len; ++i) {
    out << std::setw(2) << static_cast<int>(digest[i]);
  }
  return out.str();
}

AgentMetadata generate_metadata() {
  AgentMetadata meta;
  meta.agent_id = generate_uuid_v4();
  meta.pairing_code = generate_pairing_code();
  meta.hostname = hostname();
  meta.platform = platform();
  meta.created_at = iso8601_now();
  meta.agent_name = Config::read_string("TSH_AGENT_NAME", meta.hostname);
  meta.fingerprint = sha256_hex(meta.agent_id);
  return meta;
}

AgentMetadata read_metadata_file(const std::filesystem::path &path) {
  std::ifstream in(path);
  if (!in) {
    return {};
  }
  std::ostringstream buffer;
  buffer << in.rdbuf();
  AgentMetadata meta = parse_metadata(buffer.str());
  if (meta.agent_name.empty()) {
    meta.agent_name = meta.hostname;
  }
  if (meta.fingerprint.empty() && !meta.agent_id.empty()) {
    meta.fingerprint = sha256_hex(meta.agent_id);
  }
  return meta;
}

void write_metadata_file(const std::filesystem::path &path,
                         const AgentMetadata &meta) {
  const std::filesystem::path parent = path.parent_path();
  if (!parent.empty()) {
    std::error_code ignored;
    std::filesystem::create_directories(parent, ignored);
  }

  std::ofstream out(path, std::ios::trunc);
  if (!out) {
    std::cerr << "[AgentIdentity] Warning: could not write identity file: "
              << path << '\n';
    return;
  }
  out << AgentIdentity::format_json(meta) << '\n';
}

} // namespace

AgentMetadata AgentIdentity::load_metadata() {
  std::lock_guard<std::mutex> lock(identity_mutex());
  const std::filesystem::path path = identity_path();

  if (std::filesystem::exists(path)) {
    AgentMetadata meta = read_metadata_file(path);
    if (has_required_fields(meta)) {
      return meta;
    }
  }

  AgentMetadata meta = generate_metadata();
  write_metadata_file(path, meta);
  return meta;
}

std::string AgentIdentity::format_json(const AgentMetadata &meta) {
  std::ostringstream out;
  out << "{"
      << "\"agent_id\":\"" << json_escape(meta.agent_id) << "\","
      << "\"pairing_code\":\"" << json_escape(meta.pairing_code) << "\","
      << "\"hostname\":\"" << json_escape(meta.hostname) << "\","
      << "\"platform\":\"" << json_escape(meta.platform) << "\","
      << "\"created_at\":\"" << json_escape(meta.created_at) << "\","
      << "\"agent_name\":\"" << json_escape(meta.agent_name) << "\","
      << "\"fingerprint\":\"" << json_escape(meta.fingerprint) << "\""
      << "}";
  return out.str();
}

void AgentIdentity::save_metadata(const AgentMetadata &meta) {
  std::lock_guard<std::mutex> lock(identity_mutex());
  write_metadata_file(identity_path(), meta);
}

std::string AgentIdentity::format_human(const AgentMetadata &meta) {
  std::ostringstream out;
  out << "Agent Identity\n";
  out << "==============\n";
  out << "Agent ID: " << meta.agent_id << '\n';
  out << "Agent Name: " << meta.agent_name << '\n';
  out << "Fingerprint: " << meta.fingerprint << '\n';
  out << "Hostname: " << meta.hostname << '\n';
  out << "Platform: " << meta.platform << '\n';
  out << "Pairing code: " << meta.pairing_code << '\n';
  out << "Created At: " << meta.created_at << '\n';
  return out.str();
}

std::string AgentIdentity::new_uuid() { return generate_uuid_v4(); }

} // namespace tsh
