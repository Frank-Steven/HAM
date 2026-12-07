#pragma once

#include "ast.hpp"
#include "token.hpp"

#include <vector>

namespace ham {

// 递归下降解析器。优先级（数字越大越紧，对应规范附录的 13 级）：
//   2  is isnt subseteq subset as
//   3  where
//   4  |> <| <~
//   5  =>   （右结合）
//   6  ->   （右结合）
//   7  ||
//   8  &&
//   9  | &
//   10 == != < > <= >= <=>
//   11 + -
//   12 * / %
//   13 一元 ! ~ -
//   14 后缀 . [] $ f(...)
class Parser {
public:
  explicit Parser(std::vector<Token> tokens) : toks_(std::move(tokens)) {}

  ast::Program parseProgram();

private:
  const Token& peek(std::size_t off = 0) const;
  bool at(TokenKind kind) const;
  bool eof() const;
  const Token& take();
  bool eat(TokenKind kind);
  const Token& expect(TokenKind kind, const char* what);
  void skipNewlines();
  // 声明之间的分隔：逗号或至少一个换行
  bool atDeclSepOrEnd() const;
  void consumeDeclSep();

  ast::P parseExpr(int minPrec);
  ast::P parsePrefix();
  ast::P parsePostfix(ast::P base);
  ast::P parseParen();  // 函数（回溯判定）或结构/括号表达式
  ast::P parseBrace();  // 组合字面量 / 组合范畴 / 列举范畴 / 条件范畴
  ast::P parseArray();
  ast::P parseIf();
  ast::P parseLet();

  // 尝试把当前位置的 ( ... ) 解析为参数列表；失败返回 false 且不消耗
  bool tryParseParams(std::vector<ast::Param>& out);
  ast::Param parseParam();

  ast::Decl parseDecl();
  ast::P parseDeclValue();

  [[noreturn]] void fail(const std::string& msg) const;

  std::vector<Token> toks_;
  std::size_t pos_ = 0;
  // 解析泛型参数表 <T: U> 时为 true：> 是列表终止符，不作为比较运算符
  bool stopGt_ = false;
};

} // namespace ham
