#pragma once

#include "Ast.h"

#include <memory>
#include <string>

namespace tsh {

class Parser {
public:
  static std::shared_ptr<AstNode> parse_pipeline(const std::string &command);
};

} // namespace tsh
