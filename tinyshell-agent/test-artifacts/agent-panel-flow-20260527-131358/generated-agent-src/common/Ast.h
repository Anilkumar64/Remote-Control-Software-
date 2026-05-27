#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace tsh {

enum class OpType {
  COMMAND,
  PIPE,
  REDIRECT_OUT,
  REDIRECT_APPEND,
  REDIRECT_IN,
  BACKGROUND
};

struct AstNode {
  OpType type;
  std::string name;
  std::vector<std::string> args;
  std::shared_ptr<AstNode> left;
  std::shared_ptr<AstNode> right;
  std::string redirect_target;
  bool background = false;

  AstNode() = default;
  explicit AstNode(OpType t) : type(t) {}
  AstNode(OpType t, std::string n, std::vector<std::string> a = {})
      : type(t), name(std::move(n)), args(std::move(a)) {}
};

} // namespace tsh
