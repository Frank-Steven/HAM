#pragma once

#include <cstddef>
#include <string>

namespace ham {

enum class TokenKind {
  // 字面量
  Int,
  Float,
  Char,
  String,
  True,
  False,
  // 标识符（含 # 前缀的私有键）
  Ident,
  Underscore, // 单独的 _，语法糖参数
  // 关键字
  KwIf,
  KwElse,
  KwLet,
  KwIn,
  KwWhere,
  KwIs,
  KwIsnt,
  KwAs,
  KwSubseteq,
  KwSubset,
  KwUnsafe,
  // 标点与运算符
  LParen,
  RParen,
  LBrace,
  RBrace,
  LBracket,
  RBracket,
  Comma,
  Colon,
  Dot,
  Dollar,
  Backtick,
  Ellipsis3, // ...
  Ellipsis4, // ....
  Assign,    // =
  RecBind,   // <-
  Arrow,     // ->
  FatArrow,  // =>
  Delta,     // <|
  Pipe,      // |>
  Extend,    // <~
  Plus,
  Minus,
  Star,
  Slash,
  Percent,
  Eq,       // ==
  Ne,       // !=
  Lt,       // <
  Gt,       // >
  Le,       // <=
  Ge,       // >=
  Spaceship, // <=>
  AndAnd,   // &&
  OrOr,     // ||
  Bang,     // !
  Tilde,    // ~
  Amp,      // &
  Bar,      // |
  // 结构
  Newline,
  EndOfFile,
};

struct Token {
  TokenKind kind;
  std::string text;
  std::size_t line = 0;
  std::size_t col = 0;
};

const char* tokenKindName(TokenKind kind);

} // namespace ham
