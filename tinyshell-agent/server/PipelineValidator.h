#pragma once

#include "../common/Ast.h"

#include <cctype>
#include <memory>
#include <stdexcept>
#include <string>

namespace tsh {

class PipelineValidator {
public:
  void validate(std::shared_ptr<AstNode> ast) {
    if (!ast) {
      throw std::runtime_error("pipeline validation failed: AST is null");
    }

    std::size_t total_args = 0;
    validate_node(ast, total_args);
  }

private:
  static constexpr std::size_t kMaxNodeNameLength = 256;
  static constexpr std::size_t kMaxArgumentLength = 4096;
  static constexpr std::size_t kMaxTotalArgumentCount = 256;

  static std::string trim(const std::string &value) {
    std::size_t first = 0;
    while (first < value.size() &&
           std::isspace(static_cast<unsigned char>(value[first]))) {
      ++first;
    }

    std::size_t last = value.size();
    while (last > first &&
           std::isspace(static_cast<unsigned char>(value[last - 1]))) {
      --last;
    }

    return value.substr(first, last - first);
  }

  static bool contains_null_byte(const std::string &value) {
    return value.find('\0') != std::string::npos;
  }

  static bool contains_disallowed_control(const std::string &value) {
    for (const unsigned char ch : value) {
      if (ch < 32 && ch != ' ') {
        return true;
      }
    }
    return false;
  }

  static void validate_command_name(const AstNode &node) {
    if (trim(node.name).empty()) {
      throw std::runtime_error(
          "pipeline validation failed: COMMAND node has empty name");
    }
    if (node.name.find('/') != std::string::npos) {
      throw std::runtime_error(
          "pipeline validation failed: COMMAND name contains path traversal");
    }
    if (contains_null_byte(node.name)) {
      throw std::runtime_error(
          "pipeline validation failed: COMMAND name contains null byte");
    }
    if (contains_disallowed_control(node.name)) {
      throw std::runtime_error(
          "pipeline validation failed: COMMAND name contains non-printable "
          "character");
    }
  }

  static void validate_redirect_target(const AstNode &node) {
    if (node.redirect_target.empty()) {
      throw std::runtime_error(
          "pipeline validation failed: redirect node has empty target");
    }
    if (contains_null_byte(node.redirect_target)) {
      throw std::runtime_error(
          "pipeline validation failed: redirect target contains null byte");
    }
  }

  static void validate_node(const std::shared_ptr<AstNode> &node,
                            std::size_t &total_args) {
    if (!node) {
      return;
    }

    if (node->name.size() > kMaxNodeNameLength) {
      throw std::runtime_error(
          "pipeline validation failed: node name exceeds 256 characters");
    }

    total_args += node->args.size();
    if (total_args > kMaxTotalArgumentCount) {
      throw std::runtime_error(
          "pipeline validation failed: total argument count exceeds 256");
    }

    for (const auto &arg : node->args) {
      if (arg.size() > kMaxArgumentLength) {
        throw std::runtime_error(
            "pipeline validation failed: argument exceeds 4096 characters");
      }
    }

    switch (node->type) {
    case OpType::COMMAND:
      validate_command_name(*node);
      break;
    case OpType::PIPE:
      if (!node->left) {
        throw std::runtime_error(
            "pipeline validation failed: PIPE node has null left child");
      }
      if (!node->right) {
        throw std::runtime_error(
            "pipeline validation failed: PIPE node has null right child");
      }
      break;
    case OpType::REDIRECT_OUT:
    case OpType::REDIRECT_APPEND:
    case OpType::REDIRECT_IN:
      validate_redirect_target(*node);
      break;
    case OpType::BACKGROUND:
      break;
    }

    validate_node(node->left, total_args);
    validate_node(node->right, total_args);
  }
};

} // namespace tsh
