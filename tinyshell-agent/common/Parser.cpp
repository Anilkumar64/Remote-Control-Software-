#include "Parser.h"

#include <cctype>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace tsh {
namespace {

enum class TokenType {
  WORD,
  PIPE,
  REDIRECT_OUT,
  REDIRECT_APPEND,
  REDIRECT_IN,
  BACKGROUND
};

struct Token {
  TokenType type;
  std::string text;
};

std::string trim(const std::string &s) {
  const auto first = s.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) {
    return {};
  }
  const auto last = s.find_last_not_of(" \t\r\n");
  return s.substr(first, last - first + 1);
}

bool is_operator(char c) { return c == '|' || c == '>' || c == '<' || c == '&'; }

void push_word(std::vector<Token> &tokens, std::string &word, bool &in_word) {
  if (in_word) {
    tokens.push_back({TokenType::WORD, word});
    word.clear();
    in_word = false;
  }
}

std::vector<Token> tokenize(const std::string &command) {
  std::vector<Token> tokens;
  std::string word;
  bool in_word = false;
  bool escaped = false;
  char quote = '\0';

  for (std::size_t i = 0; i < command.size(); ++i) {
    const char c = command[i];

    if (escaped) {
      word += c;
      in_word = true;
      escaped = false;
      continue;
    }

    if (c == '\\') {
      escaped = true;
      in_word = true;
      continue;
    }

    if (quote != '\0') {
      if (c == quote) {
        quote = '\0';
      } else {
        word += c;
      }
      in_word = true;
      continue;
    }

    if (c == '\'' || c == '"') {
      quote = c;
      in_word = true;
      continue;
    }

    if (std::isspace(static_cast<unsigned char>(c))) {
      push_word(tokens, word, in_word);
      continue;
    }

    if (is_operator(c)) {
      push_word(tokens, word, in_word);
      if (c == '|') {
        tokens.push_back({TokenType::PIPE, {}});
      } else if (c == '<') {
        tokens.push_back({TokenType::REDIRECT_IN, {}});
      } else if (c == '&') {
        tokens.push_back({TokenType::BACKGROUND, {}});
      } else if (c == '>') {
        if (i + 1 < command.size() && command[i + 1] == '>') {
          tokens.push_back({TokenType::REDIRECT_APPEND, {}});
          ++i;
        } else {
          tokens.push_back({TokenType::REDIRECT_OUT, {}});
        }
      }
      continue;
    }

    word += c;
    in_word = true;
  }

  if (escaped) {
    throw std::runtime_error("invalid syntax: dangling escape");
  }
  if (quote != '\0') {
    throw std::runtime_error("invalid syntax: unterminated quote");
  }

  push_word(tokens, word, in_word);
  return tokens;
}

bool is_redirect(TokenType type) {
  return type == TokenType::REDIRECT_OUT || type == TokenType::REDIRECT_APPEND ||
         type == TokenType::REDIRECT_IN;
}

OpType redirect_op(TokenType type) {
  if (type == TokenType::REDIRECT_APPEND) {
    return OpType::REDIRECT_APPEND;
  }
  if (type == TokenType::REDIRECT_IN) {
    return OpType::REDIRECT_IN;
  }
  return OpType::REDIRECT_OUT;
}

std::shared_ptr<AstNode> make_command(const std::vector<std::string> &words) {
  if (words.empty() || words.front().empty()) {
    throw std::runtime_error("invalid syntax: missing command");
  }

  std::vector<std::string> args;
  if (words.size() > 1) {
    args.assign(words.begin() + 1, words.end());
  }
  return std::make_shared<AstNode>(OpType::COMMAND, words.front(),
                                   std::move(args));
}

std::shared_ptr<AstNode> parse_command_segment(
    const std::vector<Token> &tokens, std::size_t begin, std::size_t end) {
  std::vector<std::string> words;
  TokenType redirect_type = TokenType::WORD;
  std::string redirect_target;
  bool saw_redirect = false;

  for (std::size_t i = begin; i < end; ++i) {
    const Token &token = tokens[i];
    if (token.type == TokenType::WORD) {
      words.push_back(token.text);
      continue;
    }

    if (!is_redirect(token.type)) {
      throw std::runtime_error("invalid syntax: unexpected operator");
    }
    if (saw_redirect) {
      throw std::runtime_error("invalid syntax: multiple redirects");
    }
    if (i + 1 >= end || tokens[i + 1].type != TokenType::WORD) {
      throw std::runtime_error("invalid syntax: missing redirect target");
    }

    saw_redirect = true;
    redirect_type = token.type;
    redirect_target = tokens[i + 1].text;
    ++i;
  }

  auto command = make_command(words);
  if (!saw_redirect) {
    return command;
  }

  auto redirect = std::make_shared<AstNode>(redirect_op(redirect_type));
  redirect->left = command;
  redirect->redirect_target = redirect_target;
  return redirect;
}

std::shared_ptr<AstNode> parse_pipe_expression(const std::vector<Token> &tokens) {
  std::shared_ptr<AstNode> root;
  std::size_t segment_begin = 0;

  for (std::size_t i = 0; i <= tokens.size(); ++i) {
    if (i != tokens.size() && tokens[i].type != TokenType::PIPE) {
      continue;
    }

    if (segment_begin == i) {
      throw std::runtime_error("invalid syntax: dangling pipe");
    }

    auto stage = parse_command_segment(tokens, segment_begin, i);
    if (!root) {
      root = stage;
    } else {
      auto pipe = std::make_shared<AstNode>(OpType::PIPE);
      pipe->left = root;
      pipe->right = stage;
      root = pipe;
    }

    segment_begin = i + 1;
  }

  return root;
}

} // namespace

std::shared_ptr<AstNode> Parser::parse_pipeline(const std::string &command) {
  static constexpr std::size_t kMaxPipelineBytes = 4096;

  const std::string trimmed = trim(command);
  if (trimmed.empty()) {
    throw std::runtime_error("empty input");
  }
  if (trimmed.size() > kMaxPipelineBytes) {
    throw std::runtime_error("input exceeds maximum length");
  }
  if (trimmed.find(';') != std::string::npos) {
    throw std::runtime_error("invalid syntax: unsupported command separator");
  }

  auto tokens = tokenize(trimmed);
  if (tokens.empty()) {
    throw std::runtime_error("empty input");
  }

  bool background = false;
  for (std::size_t i = 0; i < tokens.size(); ++i) {
    if (tokens[i].type != TokenType::BACKGROUND) {
      continue;
    }
    if (i + 1 != tokens.size()) {
      throw std::runtime_error("invalid syntax: background marker must be last");
    }
    background = true;
  }

  if (background) {
    tokens.pop_back();
    if (tokens.empty()) {
      throw std::runtime_error("invalid syntax: missing command before background");
    }
  }

  auto root = parse_pipe_expression(tokens);
  if (!root) {
    throw std::runtime_error("empty input");
  }

  if (background) {
    auto node = std::make_shared<AstNode>(OpType::BACKGROUND);
    node->left = root;
    node->background = true;
    return node;
  }

  return root;
}

} // namespace tsh
