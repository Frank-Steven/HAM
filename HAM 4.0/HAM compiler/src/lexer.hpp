#pragma once

#include "token.hpp"

#include <stdexcept>
#include <string>
#include <vector>

namespace ham {

struct CompileError : std::runtime_error {
  explicit CompileError(const std::string& msg) : std::runtime_error(msg) {}
};

class Lexer {
public:
  explicit Lexer(std::string source) : src_(std::move(source)) {}

  // 词法分析，失败时抛出 CompileError（含行列信息）
  std::vector<Token> tokenize();

private:
  char peek(std::size_t off = 0) const;
  char take();
  bool startsWith(const char* s) const;
  Token make(TokenKind kind, std::string text, std::size_t line, std::size_t col) const;

  Token lexNumber();
  Token lexIdentOrKeyword();
  Token lexChar();
  Token lexString();
  Token lexOperatorOrPunct();

  std::string src_;
  std::size_t pos_ = 0;
  std::size_t line_ = 1;
  std::size_t col_ = 1;
};

} // namespace ham
