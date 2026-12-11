#pragma once

#include "token.hpp"

#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace ham::ast {

struct Expr;
using P = std::unique_ptr<Expr>;

enum class Pack { None, Rest /*...*/, All /*....*/ };

struct Param {
  std::string name;              // 组合解构参数时为空
  std::vector<std::string> keys; // 组合解构参数 ({x, y}) 的键
  bool extractAll = false;       // 全提取解构参数 ({...})
  P category;                    // 范畴标注，可为空
  Pack pack = Pack::None;
};

struct Bind {
  std::string key;
  P value;
  bool recursive = false; // <-
};

struct IntLit { long long v; };
struct FloatLit { double v; };
struct CharLit { char v; };
struct StrLit { std::string v; };
struct BoolLit { bool v; };
struct Ident { std::string name; };
struct EmptyComb {};

struct CombLit { std::vector<Bind> items; };                        // { x = 1 }
struct CombSetLit { std::vector<std::pair<std::string, P>> items; }; // { x: Int }
struct EnumSetLit { std::vector<P> items; };                        // { 0, 1, 2 }
struct CondSetLit { P pred; };                                      // { ...| f }
struct ArrayLit { std::vector<P> items; };                          // [1, 2]
struct StructLit { std::vector<P> items; };                         // (a, b)

struct Unary { TokenKind op; P operand; };
struct Binary { TokenKind op; P lhs, rhs; };

struct Lambda {
  std::vector<Param> params;
  P retCat; // 返回值范畴标注，可为空
  P body;
};

struct Generic {
  std::vector<std::pair<std::string, P>> params; // <T: U>，U 可为空
  P body;
};

struct Call { P func; std::vector<P> args; };
struct Project { P obj; std::string key; };
struct Index { P obj; P index; };
struct If { P cond, then, els; };                  // els 可为空
struct Let { P comb, body; };                      // let ... in body
struct Sugar { P inner; };                         // `... _ ...`

using Node = std::variant<IntLit, FloatLit, CharLit, StrLit, BoolLit, Ident,
                          EmptyComb, CombLit, CombSetLit, EnumSetLit, CondSetLit,
                          ArrayLit, StructLit, Unary, Binary, Lambda, Generic,
                          Call, Project, Index, If, Let, Sugar>;

struct Expr {
  Node node;
  std::size_t line = 0;
  std::size_t col = 0;
};

inline P make(Node n, std::size_t line = 0, std::size_t col = 0) {
  auto e = std::make_unique<Expr>();
  e->node = std::move(n);
  e->line = line;
  e->col = col;
  return e;
}

struct Decl {
  std::string name;                 // 提取声明 {x, y} = comb 时为空
  std::vector<std::string> pattern; // 提取声明的键
  bool extractAll = false;          // 全提取声明 {...} = comb（顶层 import 展开也借此识别）
  bool recursive = false;           // <-
  bool isUnsafe = false;            // unsafe 前缀
  P value;
  std::size_t line = 0;
  std::size_t col = 0;
};

struct Program {
  std::vector<Decl> decls;
};

} // namespace ham::ast
