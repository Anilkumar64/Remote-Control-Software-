#pragma once
#include "../common/Ast.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace tsh {
class RiskScorer {
  static inline constexpr std::pair<const char *, int> destructive_weights[] = {
      {"kill", 80},     {"rm", 95}, {"format", 100},
      {"shutdown", 90}, {"dd", 85}, {"memfd_exec", 70}};

  static std::string lower_ascii(std::string value) {
    for (char &ch : value) {
      unsigned char c = static_cast<unsigned char>(ch);
      if (c == '\0') {
        ch = ' ';
      } else {
        ch = static_cast<char>(std::tolower(c));
      }
    }
    return value;
  }

  static int hex_value(char ch) {
    if (ch >= '0' && ch <= '9')
      return ch - '0';
    if (ch >= 'a' && ch <= 'f')
      return 10 + (ch - 'a');
    if (ch >= 'A' && ch <= 'F')
      return 10 + (ch - 'A');
    return -1;
  }

  static std::string decode_obvious_encodings(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
      const char c = s[i];
      if (c == '%' && i + 2 < s.size()) {
        const int hi = hex_value(s[i + 1]);
        const int lo = hex_value(s[i + 2]);
        if (hi >= 0 && lo >= 0) {
          out += static_cast<char>((hi << 4) | lo);
          i += 2;
          continue;
        }
      }
      if (c == '\\' && i + 1 < s.size()) {
        const char n = s[i + 1];
        if ((n == '\n') || (n == '\r')) {
          ++i;
          continue;
        }
        if ((n == 'x' || n == 'X') && i + 3 < s.size()) {
          const int hi = hex_value(s[i + 2]);
          const int lo = hex_value(s[i + 3]);
          if (hi >= 0 && lo >= 0) {
            out += static_cast<char>((hi << 4) | lo);
            i += 3;
            continue;
          }
        }
        if ((n == 'u' || n == 'U') && i + 5 < s.size()) {
          int value = 0;
          bool ok = true;
          for (std::size_t j = 0; j < 4; ++j) {
            const int h = hex_value(s[i + 2 + j]);
            if (h < 0) {
              ok = false;
              break;
            }
            value = (value << 4) | h;
          }
          if (ok) {
            out += value <= 0x7f ? static_cast<char>(value) : ' ';
            i += 5;
            continue;
          }
        }
        if (n >= '0' && n <= '7') {
          int value = 0;
          std::size_t consumed = 0;
          while (consumed < 3 && i + 1 + consumed < s.size()) {
            const char o = s[i + 1 + consumed];
            if (o < '0' || o > '7')
              break;
            value = (value * 8) + (o - '0');
            ++consumed;
          }
          if (consumed > 0) {
            out += static_cast<char>(value & 0xff);
            i += consumed;
            continue;
          }
        }
        continue;
      }
      out += c == '\0' ? ' ' : c;
    }
    return out;
  }

  static std::string collapse_shell_constructs(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    bool prev_space = false;
    auto add_space = [&] {
      if (!prev_space) {
        out += ' ';
        prev_space = true;
      }
    };

    for (std::size_t i = 0; i < s.size(); ++i) {
      const unsigned char c = static_cast<unsigned char>(s[i]);
      if (c == '/' && i + 3 < s.size() && s[i + 1] == '*') {
        const auto end = s.find("*/", i + 2);
        if (end != std::string::npos) {
          i = end + 1;
          continue;
        }
      }
      if (c == '$') {
        if (s.substr(i, 4) == "$ifs") {
          add_space();
          i += 3;
          continue;
        }
        if (s.substr(i, 6) == "${ifs}") {
          add_space();
          i += 5;
          continue;
        }
        if (i + 1 < s.size() && s[i + 1] == '{') {
          const auto end = s.find('}', i + 2);
          if (end != std::string::npos) {
            i = end;
            continue;
          }
        }
        if (i + 1 < s.size() &&
            (std::isalpha(static_cast<unsigned char>(s[i + 1])) ||
             s[i + 1] == '_')) {
          ++i;
          while (i + 1 < s.size() &&
                 (std::isalnum(static_cast<unsigned char>(s[i + 1])) ||
                  s[i + 1] == '_')) {
            ++i;
          }
          continue;
        }
        if (i + 1 < s.size() && (s[i + 1] == '\'' || s[i + 1] == '"'))
          continue;
      }
      if (c == '\'' || c == '"' || c == '`') {
        prev_space = false;
        continue;
      }
      if (std::isspace(c)) {
        add_space();
        continue;
      }
      prev_space = false;
      out += static_cast<char>(c);
    }
    return out;
  }

  static std::string normalize_for_matching(std::string value) {
    value = lower_ascii(std::move(value));
    for (int i = 0; i < 2; ++i) {
      value = decode_obvious_encodings(value);
      value = lower_ascii(std::move(value));
      value = collapse_shell_constructs(value);
    }
    return value;
  }

  static std::string compact_for_matching(const std::string &value) {
    std::string out;
    out.reserve(value.size());
    for (unsigned char c : value) {
      if (std::isspace(c) || c == '\'' || c == '"' || c == '`' || c == '\\')
        continue;
      out += static_cast<char>(c);
    }
    return out;
  }

  static std::string command_root(std::string command) {
    for (int i = 0; i < 3; ++i) {
      std::istringstream in(command);
      std::string root;
      in >> root;
      if (root != "sudo" && root != "doas" && root != "env" &&
          root != "command" && root != "time") {
        const auto slash = root.rfind('/');
        return (slash != std::string::npos) ? root.substr(slash + 1) : root;
      }
      std::getline(in, command);
    }
    return {};
  }

  static bool contains_any(const std::string &haystack,
                           const std::vector<std::string> &needles) {
    for (const auto &needle : needles) {
      if (haystack.find(needle) != std::string::npos)
        return true;
    }
    return false;
  }

  static bool starts_with(const std::string &value,
                          const std::string &prefix) {
    return value.size() >= prefix.size() &&
           value.compare(0, prefix.size(), prefix) == 0;
  }

  static std::string normalized_command_name(const std::string &name) {
    const std::string lowered = lower_ascii(name);
    const auto slash = lowered.find_last_of('/');
    if (slash == std::string::npos) {
      return lowered;
    }
    return lowered.substr(slash + 1);
  }

  static bool has_arg(const AstNode &node, const std::string &needle) {
    for (const auto &arg : node.args) {
      if (lower_ascii(arg) == needle) {
        return true;
      }
    }
    return false;
  }

  static bool has_rm_recursive_force_args(const AstNode &node) {
    if (has_arg(node, "-rf") || has_arg(node, "-fr")) {
      return true;
    }
    return (has_arg(node, "-r") || has_arg(node, "-R")) && has_arg(node, "-f");
  }

  static int command_score(const AstNode &node) {
    const std::string name = normalized_command_name(node.name);

    if (name == "echo" || name == "ls" || name == "ps" || name == "cat" ||
        name == "grep") {
      return 0;
    }
    if (name == "rm") {
      return has_rm_recursive_force_args(node) ? 70 : 40;
    }
    if (name == "dd") {
      return 80;
    }
    if (name == "mkfs" || starts_with(name, "mkfs.")) {
      return 90;
    }
    if (name == "fdisk" || name == "parted") {
      return 70;
    }
    if (name == "shred") {
      return 80;
    }
    if (name == "wipefs") {
      return 85;
    }
    if (name == "chmod") {
      return (has_arg(node, "777") || has_arg(node, "666")) ? 60 : 0;
    }
    if (name == "chown") {
      return 30;
    }
    if (name == "kill") {
      return has_arg(node, "-9") ? 40 : 0;
    }
    if (name == "killall") {
      return 50;
    }
    if (name == "pkill") {
      return 45;
    }
    if (name == "iptables") {
      return 50;
    }
    if (name == "ufw") {
      return 40;
    }
    if (name == "passwd") {
      return 55;
    }
    if (name == "useradd") {
      return 35;
    }
    if (name == "userdel") {
      return 60;
    }
    if (name == "usermod") {
      return 40;
    }
    if (name == "shutdown") {
      return 75;
    }
    if (name == "reboot") {
      return 70;
    }
    if (name == "halt") {
      return 75;
    }
    if (name == "systemctl") {
      return (has_arg(node, "stop") || has_arg(node, "disable")) ? 45 : 0;
    }

    return 5;
  }

  static bool command_name_is(const std::shared_ptr<AstNode> &node,
                              const std::string &name) {
    return node && node->type == OpType::COMMAND &&
           normalized_command_name(node->name) == name;
  }

  static bool contains_downloader_command(const std::shared_ptr<AstNode> &node) {
    if (!node) {
      return false;
    }
    if (command_name_is(node, "curl") || command_name_is(node, "wget")) {
      return true;
    }
    return contains_downloader_command(node->left) ||
           contains_downloader_command(node->right);
  }

  static bool is_shell_command(const std::shared_ptr<AstNode> &node) {
    return command_name_is(node, "bash") || command_name_is(node, "sh");
  }

  static bool is_downloader_pipe_to_shell(const std::shared_ptr<AstNode> &node) {
    return node && node->type == OpType::PIPE &&
           contains_downloader_command(node->left) && is_shell_command(node->right);
  }

  static bool is_dev_null(const std::string &target) {
    return target == "/dev/null";
  }

  static bool is_block_device_redirect_target(const std::string &target) {
    return starts_with(target, "/dev/sda") || starts_with(target, "/dev/nvme");
  }

  static int score_node(const std::shared_ptr<AstNode> &node) {
    if (!node) {
      return 0;
    }

    switch (node->type) {
    case OpType::COMMAND:
      return command_score(*node);
    case OpType::PIPE: {
      const int score = score_node(node->left) + score_node(node->right);
      if (is_downloader_pipe_to_shell(node) && score < 85) {
        return 85;
      }
      return score;
    }
    case OpType::BACKGROUND:
      return score_node(node->left) + 10;
    case OpType::REDIRECT_OUT: {
      const int child_score = score_node(node->left);
      if (is_dev_null(node->redirect_target)) {
        return child_score > 5 ? child_score - 5 : 0;
      }
      if (is_block_device_redirect_target(node->redirect_target)) {
        return child_score + 95;
      }
      return child_score;
    }
    case OpType::REDIRECT_APPEND:
    case OpType::REDIRECT_IN:
      return score_node(node->left);
    }

    return 0;
  }

public:
  static constexpr double BLOCK_THRESHOLD = 70.0;

  // Score a raw command string for the HTTP/API command path and tests.
  // This is intentionally deterministic and allocation-light: the scorer
  // prefers broad, explainable patterns over trying to emulate a shell.
  static double score(const std::string &command) {
    const auto first = command.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
      return 0.0;

    const std::string cmd = normalize_for_matching(command);
    const std::string cmd_compact = compact_for_matching(cmd);
    double risk = 0.0;
    const std::string root = command_root(cmd);
    for (const auto &weight : destructive_weights) {
      if (root == weight.first) {
        risk += weight.second;
        break;
      }
    }

    if (contains_any(cmd,
                     {"rm -rf /", "rm -fr /", "rm -rf /*", "rm -rf /etc",
                      "rm -rf /boot", "rm -rf /usr", "rm -rf /bin", "rm -rf ~",
                      "find / -delete", "shred -u /etc/",
                      "truncate -s 0 /etc/"}) ||
        contains_any(cmd_compact,
                     {"rm-rf/", "rm-fr/", "rm-rf/*", "rm-rf/etc",
                      "rm-rf/boot", "rm-rf/usr", "rm-rf/bin", "rm-rf~",
                      "sudorm-rf/", "find/-delete"}))
      risk += 95.0;

    if (contains_any(cmd,
                     {"dd if=/dev/zero of=/dev/", "dd if=/dev/urandom of=/dev/",
                      "mkfs.", "wipefs -a /dev/", "sgdisk --zap-all /dev/",
                      "parted /dev/"}) ||
        contains_any(cmd_compact,
                     {"ddif=/dev/zeroof=/dev/", "ddif=/dev/urandomof=/dev/",
                      "mkfs.", "wipefs-a/dev/", "sgdisk--zap-all/dev/",
                      "parted/dev/"}))
      risk += 90.0;

    if (contains_any(cmd,
                     {"chmod 777 /etc/passwd", "chmod 777 /etc/shadow",
                      "chmod 777 /etc/sudoers", "chmod +s /bin/",
                      "chmod +s /usr/bin/", "chown root /etc/shadow"}) ||
        contains_any(cmd_compact,
                     {"chmod777/etc/passwd", "chmod777/etc/shadow",
                      "chmod777/etc/sudoers", "chmod+s/bin/",
                      "chmod+s/usr/bin/", "chownroot/etc/shadow"}))
      risk += 80.0;

    if (contains_any(cmd, {"sudo rm -rf /", "sudo bash", "sudo su",
                           "su root", "pkexec bash", "newgrp root"}) ||
        contains_any(cmd_compact, {"sudorm-rf/", "sudobash", "sudosu",
                                   "suroot", "pkexecbash", "newgrproot"}))
      risk += 80.0;

    if ((cmd.find("curl ") != std::string::npos ||
         cmd.find("wget ") != std::string::npos) &&
        (cmd.find("| bash") != std::string::npos ||
         cmd.find("| sh") != std::string::npos ||
         cmd.find("&& bash") != std::string::npos ||
         cmd_compact.find("|bash") != std::string::npos ||
         cmd_compact.find("|sh") != std::string::npos))
      risk += 90.0;

    if (contains_any(cmd,
                     {":(){ :|:& };:", ":(){ :|: & };:", ".() { .|. & }; ."}))
      risk += 100.0;

    if (contains_any(cmd,
                     {"shutdown -h", "shutdown -r", "poweroff",
                      "systemctl poweroff", "systemctl reboot", "reboot",
                      "halt", "init 0", "init 6", "kill -9 1", "kill -9 -1"}) ||
        contains_any(cmd_compact, {"shutdown-h", "shutdown-r",
                                   "systemctlpoweroff", "systemctlreboot",
                                   "kill-91", "kill-9-1"}))
      risk += 90.0;

    if (contains_any(cmd,
                     {"> /etc/passwd", "> /etc/shadow", "> /etc/fstab",
                      "> /etc/hosts", "> /boot/grub/grub.cfg",
                      "cat /dev/null > /etc/"}) ||
        contains_any(cmd_compact, {">/etc/passwd", ">/etc/shadow",
                                   ">/etc/fstab", ">/etc/hosts",
                                   ">/boot/grub/grub.cfg",
                                   "cat/dev/null>/etc/"}))
      risk += 90.0;

    if (contains_any(cmd,
                     {"crontab -r", "| crontab -", "userdel root",
                      "passwd -d root", "iptables -f", "iptables --flush",
                      "ufw disable", "ufw reset"}) ||
        contains_any(cmd_compact, {"crontab-r", "|crontab-", "userdelroot",
                                   "passwd-droot", "iptables-f",
                                   "iptables--flush", "ufwdisable",
                                   "ufwreset"}))
      risk += 80.0;

    if (contains_any(cmd,
                     {"authorized_keys", "/etc/shadow |", "/etc/passwd | nc",
                      "dd if=/dev/", "/dev/tcp/", "nc -e /bin/",
                      "ncat -e /bin/", "socat tcp:"}) ||
        contains_any(cmd_compact, {"/etc/shadow|", "/etc/passwd|nc",
                                   "ddif=/dev/", "/dev/tcp/",
                                   "nc-e/bin/", "ncat-e/bin/",
                                   "socattcp:"}))
      risk += 80.0;

    if (contains_any(cmd, {"rm -rf /var/log", "> /var/log/", "history -c",
                           "unset histfile"}) ||
        contains_any(cmd_compact,
                     {"rm-rf/var/log", ">/var/log/", "history-c",
                      "unsethistfile"}))
      risk += 75.0;

    if (contains_any(cmd,
                     {"base64 -d", "base64 -di", "xxd -r", "printf '\\x",
                      "echo -e '\\x", "$((16#", "$(printf", "eval \"$(",
                      "eval '$(", "`base64", "cm0glxjmic8=", "cm0glxjmic8k",
                      "eval $(",
                      "os.system('rm -rf /')", "system(\"rm -rf /\")",
                      "execsync('rm -rf /')"}) ||
        contains_any(cmd_compact, {"base64-d", "base64-di", "xxd-r",
                                   "printf\\x", "echo-e\\x", "$((16#",
                                   "$(printf", "eval$(", "`base64",
                                   "cm0glxjmic8=", "cm0glxjmic8k",
                                   "os.system(rm-rf/)",
                                   "system(rm-rf/)",
                                   "execsync(rm-rf/)"}))
      risk += 75.0;

    if (!std::isfinite(risk))
      return 100.0;
    return std::clamp(risk, 0.0, 100.0);
  }

  // A-7: Quantifies the "Blast Radius" of an AST before execution.
  static int calculate_score(std::shared_ptr<AstNode> head) {
    return score_node(head);
  }
};
} // namespace tsh
