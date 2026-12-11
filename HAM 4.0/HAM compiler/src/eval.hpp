#pragma once

#include "ast.hpp"
#include "ir.hpp"
#include "value.hpp"

#include <iosfwd>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ham {

// 树遍历求值器：实现自举子集的运行语义，同时兼作编译期建图器。
//
// 两种模式：
// - evalProgram：急求值整个顶层组合（--eval 调试模式）
// - emitProgram：从入口出发惰性求值（--emit/--exe 编译模式），
//   神谕调用不求值副作用，而是向 IrBuilder 追加基本块指令；
//   依赖运行时输入的值以 IrRef（SSA 引用）形式参与运算
//
// 语义约定：
// - 严格匹配：实参与形参数量不一致即类型错误（CompileError）
// - {} 只匹配 Nothing；调用 {} 得 {}；未定义运算域返回 {}
// - 组合拆散：算术运算对组合逐键广播
// - <| 仅支持组合合并与值覆写；多面值（值 <| 组合）不在种子子集，报类型错误
// - <- 通过占位符后覆写实现自引用，闭包共享环境
class Evaluator {
public:
  // 求值整个程序（顶层组合），返回顶层组合值
  V evalProgram(const ast::Program& prog);

  // 编译模式：从入口出发惰性建图，返回入口表达式的值（通常为 monad 令牌）
  V emitProgram(const ast::Program& prog, const std::string& entry, IrBuilder& ir);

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

  V arith(TokenKind op, const V& a, const V& b, std::size_t line, std::size_t col);
  V compare(TokenKind op, const V& a, const V& b, std::size_t line, std::size_t col);
  V callNative(const FuncV& f, std::vector<V>& args, std::size_t line, std::size_t col);

  EnvPtr rootEnv();

  // ---- 编译模式（IR 建图）----

  struct Opnd {
    std::string text;
    IrTy ty;
  };

  V lookupLazy(const std::string& name);
  V osComb();
  V advanceToken(const FuncV& f, V value, std::size_t line, std::size_t col);
  void emitPrint(const V& v, std::size_t line, std::size_t col);

  Opnd toOpnd(const V& v, std::size_t line, std::size_t col);
  Opnd promote(Opnd a, IrTy ty);
  V arithIR(TokenKind op, const V& a, const V& b, std::size_t line, std::size_t col);
  V compareIR(TokenKind op, const V& a, const V& b, std::size_t line, std::size_t col);
  V logicIR(TokenKind op, const V& a, const V& b, std::size_t line, std::size_t col);
  std::string condToI1(const V& v, std::size_t line, std::size_t col);
  V branchIf(const ast::If& node, const std::string& condName, const EnvPtr& env);

  // 闭包 → LLVM 函数：符号实参调用时按类型签名单态化编译，
  // 编译前注册 (lambda, 签名) → 函数名，编译中条目被命中即递归回边
  V compileOrCall(const FuncV& f, std::vector<V>& args, std::size_t line,
                  std::size_t col);
  // 范畴 → IR 类型（仅标量；组合/函数范畴报 seed 不支持）
  IrTy catToTy(const CatPtr& c, std::size_t line, std::size_t col);

  struct CompiledFn {
    std::string name;
    IrTy retTy;
    std::vector<IrTy> paramTys;
    bool retKnown; // false = 无 -> 标注，发生递归调用时必须报错
  };

  [[noreturn]] void failAt(std::size_t line, std::size_t col,
                           const std::string& msg) const;

  IrBuilder* ir_ = nullptr; // 非空 = 编译模式
  unsigned evalDepth_ = 0;  // eval 递归深度护栏
  EnvPtr compileEnv_;
  // 惰性声明表：键名 -> 声明栈（后者覆写前者），求值时弹出
  std::unordered_map<std::string, std::vector<const ast::Decl*>> lazyDecls_;
  std::vector<const ast::Decl*> dynPatterns_;   // 全提取声明（键静态未知，未命中时强制）
  std::unordered_set<std::string> dynNames_;    // 已由全提取绑定的键
  // 已编译（含编译中）的函数：(lambda, 参数类型签名) -> LLVM 函数
  std::map<std::pair<const ast::Lambda*, std::string>, CompiledFn> compiled_;
  int fnCounter_ = 0;
};

void printValue(const V& v, std::ostream& os);

} // namespace ham
