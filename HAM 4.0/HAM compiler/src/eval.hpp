#pragma once

#include "ast.hpp"
#include "value.hpp"

#include <iosfwd>

namespace ham {

// 树遍历求值器：实现自举子集的运行语义。
// 说明：
// - 严格匹配：实参与形参数量不一致即类型错误（CompileError）
// - {} 只匹配 Nothing；调用 {} 得 {}；未定义运算域返回 {}
// - 组合拆散：算术运算对组合逐键广播
// - <| 仅支持组合合并与值覆写；多面值（值 <| 组合）不在种子子集，报类型错误
// - <- 通过占位符后覆写实现自引用，闭包共享环境
class Evaluator {
public:
  // 求值整个程序（顶层组合），返回顶层组合值
  V evalProgram(const ast::Program& prog);

  V eval(const ast::Expr& e, const EnvPtr& env);
  V callValue(const V& fn, std::vector<V> args, std::size_t line, std::size_t col);

  static bool truthy(const V& v);
  static bool matchCat(const V& v, const CatPtr& c);

private:
  V evalBinary(const ast::Binary& b, const EnvPtr& env);
  V evalCombLit(const ast::CombLit& c, const EnvPtr& env);
  V evalCall(const ast::Call& c, const EnvPtr& env);

  // 严格求范畴：结果必须是范畴值，否则报错
  CatPtr evalCat(const ast::Expr& e, const EnvPtr& env);
  // 宽松求范畴：不是范畴值（如未绑定的泛型参数）时返回 nullptr
  CatPtr tryEvalCat(const ast::Expr& e, const EnvPtr& env);

  V arith(TokenKind op, const V& a, const V& b);
  V compare(TokenKind op, const V& a, const V& b);
  V callNative(Native n, std::vector<V>& args, std::size_t line, std::size_t col);

  EnvPtr rootEnv();

  [[noreturn]] void failAt(std::size_t line, std::size_t col,
                           const std::string& msg) const;
};

void printValue(const V& v, std::ostream& os);

} // namespace ham
