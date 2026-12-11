#include "eval.hpp"

#include "lexer.hpp"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <ostream>
#include <sstream>
#include <vector>

namespace ham {

namespace {

std::string fmtDouble(double x); // 定义在文件后部

// eval 步数统计（HAM_EVAL_STATS=1 启用）：定位 bootstrap 自编译的性能热点
struct EvalStats {
  bool on = std::getenv("HAM_EVAL_STATS") != nullptr;
  unsigned long long evalSteps = 0;
  unsigned long long combCmp = 0;
  unsigned long long arrCopies = 0;
  unsigned long long maxDepth = 0;
  unsigned long long next = 200000000; // 每 2×10^8 步打印一次
  ~EvalStats() {
    if (on)
      std::cerr << "\n[eval-stats] evalSteps=" << evalSteps
                << " combCmp=" << combCmp << " arrCopies=" << arrCopies
                << " maxDepth=" << maxDepth << "\n";
  }
  void step() {
    if (!on) return;
    ++evalSteps;
    if (evalSteps >= next) {
      std::cerr << "[eval-stats] evalSteps=" << evalSteps
                << " combCopies=" << arrCopies << "\n";
      next += 200000000;
    }
  }
};
EvalStats g_stats;

// 最近求值位置的环形缓冲：深度护栏触发时转储，定位无限互递归环路
struct TraceRing {
  static constexpr size_t N = 24;
  std::size_t lines[N] = {};
  std::size_t cols[N] = {};
  size_t pos = 0;
  void push(std::size_t l, std::size_t c) {
    lines[pos] = l;
    cols[pos] = c;
    pos = (pos + 1) % N;
  }
  void dump() const {
    std::cerr << "[eval-trace] 最近求值位置（旧→新）:\n";
    for (size_t k = 0; k < N; ++k) {
      size_t i = (pos + k) % N;
      if (lines[i]) std::cerr << "  L" << lines[i] << ":" << cols[i] << "\n";
    }
  }
};
TraceRing g_trace;

// 完整求值栈记录（仅 HAM_EVAL_STATS=1）：深度护栏触发时全量写入文件，供环路结构分析
std::vector<std::pair<std::size_t, std::size_t>> g_stack;
void dumpStack() {
  std::ofstream f("/tmp/eval_stack.txt");
  for (auto& p : g_stack) f << p.first << ":" << p.second << "\n";
}

bool isNum(const V& v) {
  return std::holds_alternative<long long>(v->v) ||
         std::holds_alternative<double>(v->v);
}

double asDouble(const V& v) {
  if (auto* i = std::get_if<long long>(&v->v)) return static_cast<double>(*i);
  return std::get<double>(v->v);
}

// 值面相等；不可判定时返回 false（与 3.0 一致：函数、组合不参与 ==）
bool valuesEqual(const V& a, const V& b) {
  if (isNum(a) && isNum(b)) return asDouble(a) == asDouble(b);
  if (auto* x = std::get_if<char>(&a->v))
    if (auto* y = std::get_if<char>(&b->v)) return *x == *y;
  if (auto* x = std::get_if<std::string>(&a->v))
    if (auto* y = std::get_if<std::string>(&b->v)) return *x == *y;
  if (auto* x = std::get_if<bool>(&a->v))
    if (auto* y = std::get_if<bool>(&b->v)) return *x == *y;
  if (auto* x = std::get_if<CatPtr>(&a->v))
    if (auto* y = std::get_if<CatPtr>(&b->v)) {
      auto* bx = std::get_if<CatV::Builtin>(&(*x)->v);
      auto* by = std::get_if<CatV::Builtin>(&(*y)->v);
      return bx && by && bx->name == by->name;
    }
  return false;
}

const char* nativeName(Native n) {
  switch (n) {
  case Native::ArrayAt: return "Array.at";
  case Native::ArrayModify: return "Array.modify";
  case Native::ArrayLength: return "Array.length";
  case Native::ArrayConcat: return "Array.concat";
  case Native::ArrayMap: return "Array.map";
  case Native::ArrayFilter: return "Array.filter";
  case Native::ArrayFold: return "Array.fold";
  case Native::Import: return "import";
  case Native::OsOutput: return "os.output";
  case Native::OsInput: return "os.input";
  case Native::OsInputInt: return "os.inputInt";
  case Native::OsRandom: return "os.random";
  case Native::OsReadFile: return "os.readFile";
  case Native::OsWriteFile: return "os.writeFile";
  case Native::Str: return "str";
  case Native::Code: return "code";
  }
  return "<native>";
}

} // namespace

bool Evaluator::truthy(const V& v) {
  if (std::holds_alternative<IrRef>(v->v))
    throw CompileError(
        "eval: 符号值无法判定真假（seed：动态条件请用比较运算产生 Bool）");
  if (auto* x = std::get_if<bool>(&v->v)) return *x;
  if (auto* x = std::get_if<long long>(&v->v)) return *x != 0;
  if (auto* x = std::get_if<double>(&v->v)) return *x != 0.0;
  if (auto* x = std::get_if<char>(&v->v)) return *x != '\0';
  if (auto* x = std::get_if<std::string>(&v->v)) return !x->empty();
  if (auto* x = std::get_if<ArrayV>(&v->v)) return !x->items.empty();
  return !isEmpty(v); // 组合、函数、范畴为真；{} 为假
}

void Evaluator::failAt(std::size_t line, std::size_t col, const std::string& msg) const {
  throw CompileError("eval: line " + std::to_string(line) + ", col " +
                     std::to_string(col) + ": " + msg);
}

EnvPtr Evaluator::rootEnv() {
  auto env = std::make_shared<Env>();
  for (const char* name :
       {"Int", "Float", "Char", "Bool", "String", "Nothing", "Anything", "Any",
        "Something", "Sth", "Empty", "Function", "Set"}) {
    env->define(name, catVal(CatV{CatV::Builtin{name}}));
  }
  // Array 组合：内建数组 API（数组创建用字面量 [...]，种子不支持 Array(...)）
  CombV arr;
  arr.items = {{"at", nativeFn(Native::ArrayAt)},
               {"modify", nativeFn(Native::ArrayModify)},
               {"length", nativeFn(Native::ArrayLength)},
               {"concat", nativeFn(Native::ArrayConcat)},
               {"map", nativeFn(Native::ArrayMap)},
               {"filter", nativeFn(Native::ArrayFilter)},
               {"fold", nativeFn(Native::ArrayFold)}};
  env->define("Array", makeVal(std::move(arr)));
  env->define("import", nativeFn(Native::Import));
  // 纯内建：字符串化与字符码点（bootstrap 发射器的硬依赖）
  env->define("str", nativeFn(Native::Str));
  env->define("code", nativeFn(Native::Code));
  return env;
}

V Evaluator::evalProgram(const ast::Program& prog) {
  EnvPtr top = rootEnv();
  auto result = std::make_shared<Value>();
  CombV out;
  for (const auto& decl : prog.decls) {
    if (decl.extractAll) {
      // 全提取声明 {...} = comb
      V v = eval(*decl.value, top);
      auto* comb = std::get_if<CombV>(&v->v);
      if (!comb)
        failAt(decl.line, decl.col, "type error: 全提取声明的右侧不是组合");
      for (auto& [k, item] : comb->items) {
        top->define(k, item);
        out.set(k, item);
      }
      continue;
    }
    if (!decl.pattern.empty()) {
      // 提取声明 {x, y} = comb
      V v = eval(*decl.value, top);
      auto* comb = std::get_if<CombV>(&v->v);
      if (!comb)
        failAt(decl.line, decl.col, "type error: 提取声明的右侧不是组合");
      for (const auto& key : decl.pattern) {
        V item = comb->find(key) ? *comb->find(key) : emptyVal();
        top->define(key, item);
        out.set(key, item);
      }
      continue;
    }
    if (decl.recursive) {
      // <-：先放占位符，求值后覆写，使闭包可自引用
      top->define(decl.name, emptyVal());
      V v = eval(*decl.value, top);
      top->define(decl.name, v);
      out.set(decl.name, v);
    } else {
      V v = eval(*decl.value, top);
      top->define(decl.name, v);
      out.set(decl.name, v);
    }
  }
  result->v = std::move(out);
  return result;
}

V Evaluator::eval(const ast::Expr& e, const EnvPtr& env) {
  g_stats.step();
  if (g_stats.on) g_trace.push(e.line, e.col);
  // 深度护栏：无限递归（如 {} 沿递归扫描器传播）转为可诊断错误而非 bus error
  // 上限由 HAM_EVAL_DEPTH 覆盖；默认 2000 万（解释执行自编译的惰性依赖链嵌套极深，
  // 需配合 main.cpp 的大栈 pthread 使用）
  static const unsigned depthLimit = [] {
    const char* s = std::getenv("HAM_EVAL_DEPTH");
    return s ? static_cast<unsigned>(std::strtoul(s, nullptr, 10)) : 20000000u;
  }();
  if (++evalDepth_ > depthLimit) {
    --evalDepth_;
    g_trace.dump();
    dumpStack();
    failAt(e.line, e.col, "eval: 递归深度超限（疑似 {} 传播导致的无限递归）");
  }
  if (g_stats.on && evalDepth_ > g_stats.maxDepth) g_stats.maxDepth = evalDepth_;
  struct DepthGuard {
    unsigned& d;
    bool traced;
    ~DepthGuard() {
      --d;
      if (traced) g_stack.pop_back();
    }
  } guard{evalDepth_, g_stats.on};
  if (g_stats.on) g_stack.emplace_back(e.line, e.col);
  return std::visit(
      [&](auto& node) -> V {
        using T = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<T, ast::IntLit>) {
          return intVal(node.v);
        } else if constexpr (std::is_same_v<T, ast::FloatLit>) {
          return floatVal(node.v);
        } else if constexpr (std::is_same_v<T, ast::CharLit>) {
          return charVal(node.v);
        } else if constexpr (std::is_same_v<T, ast::StrLit>) {
          return strVal(node.v);
        } else if constexpr (std::is_same_v<T, ast::BoolLit>) {
          return boolVal(node.v);
        } else if constexpr (std::is_same_v<T, ast::Ident>) {
          V found = env->lookup(node.name);
          // 编译模式：未命中的名字尝试惰性声明表（入口驱动的按需求值）
          if (!found && ir_) found = lookupLazy(node.name);
          return found ? found : emptyVal(); // 未定义名称默认为 {}
        } else if constexpr (std::is_same_v<T, ast::EmptyComb>) {
          return emptyVal();
        } else if constexpr (std::is_same_v<T, ast::CombLit>) {
          return evalCombLit(node, env);
        } else if constexpr (std::is_same_v<T, ast::CombSetLit>) {
          CatV::Comb comb;
          for (auto& [k, cat] : node.items)
            comb.fields.emplace_back(k, evalCat(*cat, env));
          return catVal(CatV{std::move(comb)});
        } else if constexpr (std::is_same_v<T, ast::EnumSetLit>) {
          CatV::Enum en;
          for (auto& item : node.items) en.values.push_back(eval(*item, env));
          return catVal(CatV{std::move(en)});
        } else if constexpr (std::is_same_v<T, ast::CondSetLit>) {
          failAt(e.line, e.col, "seed 不支持条件范畴 {...| f} 的求值");
        } else if constexpr (std::is_same_v<T, ast::ArrayLit>) {
          ArrayV arr;
          for (auto& item : node.items) arr.items.push_back(eval(*item, env));
          return makeVal(std::move(arr));
        } else if constexpr (std::is_same_v<T, ast::StructLit>) {
          failAt(e.line, e.col, "结构 () 是神谕，不能作为值参与规约");
        } else if constexpr (std::is_same_v<T, ast::Unary>) {
          V operand = eval(*node.operand, env);
          switch (node.op) {
          case TokenKind::Bang:
            if (isEmpty(operand)) return emptyVal(); // !{} = {}
            return boolVal(!truthy(operand));
          case TokenKind::Minus: {
            std::function<V(const V&)> neg = [&](const V& v) -> V {
              if (auto* c = std::get_if<CombV>(&v->v)) {
                // 组合拆散：逐键取负
                CombV out;
                for (auto& [k, item] : c->items) out.set(k, neg(item));
                return makeVal(std::move(out));
              }
              if (auto* i = std::get_if<long long>(&v->v)) return intVal(-*i);
              if (auto* d = std::get_if<double>(&v->v)) return floatVal(-*d);
              return emptyVal();
            };
            return neg(operand);
          }
          case TokenKind::Tilde:
            failAt(e.line, e.col, "seed 不支持补集 ~ 的求值");
          default:
            failAt(e.line, e.col, "unknown unary operator");
          }
        } else if constexpr (std::is_same_v<T, ast::Binary>) {
          return evalBinary(node, env);
        } else if constexpr (std::is_same_v<T, ast::Lambda>) {
          FuncV f;
          f.lambda = &node;
          f.env = env;
          return funcVal(std::move(f));
        } else if constexpr (std::is_same_v<T, ast::Generic>) {
          // 种子期泛型擦除：约束由将来的静态检查保证，运行时跳过
          return eval(*node.body, env);
        } else if constexpr (std::is_same_v<T, ast::Call>) {
          return evalCall(node, env);
        } else if constexpr (std::is_same_v<T, ast::Project>) {
          V obj = eval(*node.obj, env);
          if (isEmpty(obj)) return emptyVal();
          auto* comb = std::get_if<CombV>(&obj->v);
          if (!comb) return emptyVal();
          const V* found = comb->find(node.key);
          if (!found) return emptyVal();
          // 从组合中取出的神谕函数捕获宿主组合（世界令牌）
          if (auto* fv = std::get_if<FuncV>(&(*found)->v); fv && fv->isNative) {
            FuncV copy = *fv;
            copy.capture = obj;
            // 零参神谕与值等价（HAM：值和零参函数可以互相转化）：投影即调用
            if (copy.native == Native::OsInput ||
                copy.native == Native::OsInputInt ||
                copy.native == Native::OsRandom)
              return callValue(makeVal(std::move(copy)), {}, e.line, e.col);
            return makeVal(std::move(copy));
          }
          return *found;
          // TODO(seed): # 私有键的外部访问检查
        } else if constexpr (std::is_same_v<T, ast::Index>) {
          V obj = eval(*node.obj, env);
          V idx = eval(*node.index, env);
          auto* i = std::get_if<long long>(&idx->v);
          if (!i) return emptyVal();
          if (auto* arr = std::get_if<ArrayV>(&obj->v)) {
            if (*i < 0 || static_cast<std::size_t>(*i) >= arr->items.size())
              return emptyVal();
            return arr->items[static_cast<std::size_t>(*i)];
          }
          if (auto* s = std::get_if<std::string>(&obj->v)) {
            if (*i < 0 || static_cast<std::size_t>(*i) >= s->size())
              return emptyVal();
            return charVal((*s)[static_cast<std::size_t>(*i)]);
          }
          return emptyVal();
        } else if constexpr (std::is_same_v<T, ast::If>) {
          V cond = eval(*node.cond, env);
          // 编译模式 + 符号条件：发射 br/phi 控制流
          if (ir_ && std::holds_alternative<IrRef>(cond->v))
            return branchIf(node, condToI1(cond, e.line, e.col), env);
          if (truthy(cond)) return eval(*node.then, env);
          if (node.els) return eval(*node.els, env);
          return emptyVal();
        } else if constexpr (std::is_same_v<T, ast::Let>) {
          V comb = eval(*node.comb, env);
          auto* c = std::get_if<CombV>(&comb->v);
          auto child = std::make_shared<Env>();
          child->parent = env;
          if (c)
            for (auto& [k, item] : c->items) child->define(k, item);
          return eval(*node.body, child);
        } else if constexpr (std::is_same_v<T, ast::Sugar>) {
          // 反引号糖在解析期已脱糖为 Lambda，不应到达这里
          failAt(e.line, e.col, "internal: Sugar 节点未被脱糖");
        }
      },
      e.node);
}

V Evaluator::evalCombLit(const ast::CombLit& c, const EnvPtr& env) {
  auto child = std::make_shared<Env>();
  child->parent = env;
  CombV out;
  for (auto& b : c.items) {
    if (b.recursive) {
      child->define(b.key, emptyVal());
      V v = eval(*b.value, child);
      child->define(b.key, v);
      out.set(b.key, v);
    } else {
      V v = eval(*b.value, child);
      child->define(b.key, v);
      out.set(b.key, v);
    }
  }
  return makeVal(std::move(out));
}

V Evaluator::evalCall(const ast::Call& c, const EnvPtr& env) {
  V fn = eval(*c.func, env);
  std::vector<V> args;
  for (auto& a : c.args) args.push_back(eval(*a, env));
  return callValue(fn, std::move(args), c.func->line, c.func->col);
}

V Evaluator::evalBinary(const ast::Binary& b, const EnvPtr& env) {
  const TokenKind op = b.op;

  // where：右侧组合作为临时作用域求左侧
  if (op == TokenKind::KwWhere) {
    V comb = eval(*b.rhs, env);
    auto child = std::make_shared<Env>();
    child->parent = env;
    if (auto* c = std::get_if<CombV>(&comb->v))
      for (auto& [k, item] : c->items) child->define(k, item);
    return eval(*b.lhs, child);
  }

  // 函数范畴构造：lhs 是范畴或范畴结构
  if (op == TokenKind::Arrow) {
    std::vector<CatPtr> params;
    if (auto* s = std::get_if<ast::StructLit>(&b.lhs->node)) {
      for (auto& item : s->items) params.push_back(evalCat(*item, env));
    } else {
      params.push_back(evalCat(*b.lhs, env));
    }
    CatPtr ret = evalCat(*b.rhs, env);
    return catVal(CatV{CatV::Func{std::move(params), ret}});
  }

  V lhs = eval(*b.lhs, env);
  V rhs = eval(*b.rhs, env);

  switch (op) {
  case TokenKind::Delta: { // <|
    if (isEmpty(lhs)) return rhs; // {} 是 <| 的恒等元
    if (isEmpty(rhs)) return lhs;
    auto* lc = std::get_if<CombV>(&lhs->v);
    auto* rc = std::get_if<CombV>(&rhs->v);
    if (lc && rc) {
      CombV out = *lc;
      for (auto& [k, item] : rc->items) out.set(k, item);
      return makeVal(std::move(out));
    }
    if (!lc && !rc) return rhs; // 值覆写：右侧优先
    failAt(b.lhs->line, b.lhs->col,
           "type error: seed 不支持值 <| 组合 的多面值");
  }
  case TokenKind::Pipe: { // |>
    auto args = std::vector<V>{lhs};
    return callValue(rhs, std::move(args), b.rhs->line, b.rhs->col);
  }
  case TokenKind::Extend:
    failAt(b.lhs->line, b.lhs->col, "seed 不支持 <~ 的求值");
  case TokenKind::Plus:
  case TokenKind::Minus:
  case TokenKind::Star:
  case TokenKind::Slash:
  case TokenKind::Percent:
    return arith(op, lhs, rhs, b.lhs->line, b.lhs->col);
  case TokenKind::Lt:
  case TokenKind::Gt:
  case TokenKind::Le:
  case TokenKind::Ge:
  case TokenKind::Spaceship:
    return compare(op, lhs, rhs, b.lhs->line, b.lhs->col);
  case TokenKind::AndAnd:
  case TokenKind::OrOr:
    if (ir_ && (std::holds_alternative<IrRef>(lhs->v) ||
                std::holds_alternative<IrRef>(rhs->v)))
      return logicIR(op, lhs, rhs, b.lhs->line, b.lhs->col);
    if (op == TokenKind::AndAnd) return boolVal(truthy(lhs) && truthy(rhs));
    return boolVal(truthy(lhs) || truthy(rhs));
  case TokenKind::Eq:
  case TokenKind::Ne: {
    V eq;
    if (isEmpty(lhs) && isEmpty(rhs)) {
      eq = boolVal(true);
    } else if (isEmpty(lhs) || isEmpty(rhs)) {
      eq = emptyVal();
    } else if (std::holds_alternative<CombV>(lhs->v) ||
               std::holds_alternative<FuncV>(lhs->v) ||
               std::holds_alternative<ArrayV>(lhs->v) ||
               std::holds_alternative<CombV>(rhs->v) ||
               std::holds_alternative<FuncV>(rhs->v) ||
               std::holds_alternative<ArrayV>(rhs->v)) {
      eq = emptyVal(); // 组合、函数、数组不在 == 定义域
    } else {
      eq = boolVal(valuesEqual(lhs, rhs));
    }
    if (op == TokenKind::Ne && !isEmpty(eq)) return boolVal(!truthy(eq));
    return eq;
  }
  case TokenKind::Bar: { // |
    auto* lc = std::get_if<CatPtr>(&lhs->v);
    auto* rc = std::get_if<CatPtr>(&rhs->v);
    if (lc && rc) return catVal(CatV{CatV::Union{*lc, *rc}});
    if (auto* arr = std::get_if<ArrayV>(&lhs->v)) {
      // 数组过滤：arr | pred
      ArrayV out;
      for (auto& item : arr->items) {
        V keep = callValue(rhs, {item}, b.rhs->line, b.rhs->col);
        if (truthy(keep)) out.items.push_back(item);
      }
      return makeVal(std::move(out));
    }
    return emptyVal();
  }
  case TokenKind::Amp: { // &
    auto* lc = std::get_if<CatPtr>(&lhs->v);
    auto* rc = std::get_if<CatPtr>(&rhs->v);
    if (lc && rc) return catVal(CatV{CatV::Inter{*lc, *rc}});
    return emptyVal();
  }
  case TokenKind::KwIs: {
    auto* c = std::get_if<CatPtr>(&rhs->v);
    if (!c) return emptyVal();
    return boolVal(matchCat(lhs, *c));
  }
  case TokenKind::KwIsnt: {
    auto* c = std::get_if<CatPtr>(&rhs->v);
    if (!c) return emptyVal();
    return boolVal(!matchCat(lhs, *c));
  }
  case TokenKind::KwAs: {
    auto* c = std::get_if<CatPtr>(&rhs->v);
    if (!c) return emptyVal();
    return matchCat(lhs, *c) ? lhs : emptyVal();
  }
  case TokenKind::KwSubseteq:
  case TokenKind::KwSubset: {
    auto* lc = std::get_if<CatPtr>(&lhs->v);
    auto* rc = std::get_if<CatPtr>(&rhs->v);
    if (!lc || !rc) return emptyVal();
    // 种子期最小实现：内建同名、并集分配
    std::function<bool(const CatPtr&, const CatPtr&)> sub =
        [&](const CatPtr& a, const CatPtr& c) -> bool {
      if (auto* bc = std::get_if<CatV::Builtin>(&c->v)) {
        // Anything/Any/Something/Sth 是顶范畴：任何范畴都是其子范畴
        const auto& name = bc->name;
        if (name == "Anything" || name == "Any" || name == "Something" ||
            name == "Sth")
          return true;
      }
      if (auto* ba = std::get_if<CatV::Builtin>(&a->v))
        if (auto* bc = std::get_if<CatV::Builtin>(&c->v)) return ba->name == bc->name;
      if (auto* u = std::get_if<CatV::Union>(&c->v))
        return sub(a, u->a) || sub(a, u->b);
      if (auto* u = std::get_if<CatV::Union>(&a->v))
        return sub(u->a, c) && sub(u->b, c);
      return false;
    };
    bool le = sub(*lc, *rc);
    if (op == TokenKind::KwSubseteq) return boolVal(le);
    return boolVal(le && !sub(*rc, *lc));
  }
  default:
    failAt(b.lhs->line, b.lhs->col,
           std::string("eval: 未实现的运算符 ") + tokenKindName(op));
  }
}

V Evaluator::arith(TokenKind op, const V& a, const V& b, std::size_t line,
                   std::size_t col) {
  // 组合拆散：逐键参与运算
  if (auto* lc = std::get_if<CombV>(&a->v)) {
    CombV out;
    if (auto* rc = std::get_if<CombV>(&b->v)) {
      for (auto& [k, va] : lc->items) {
        const V* vb = rc->find(k);
        if (!vb)
          throw CompileError("eval: type error: 组合运算的键集合不一致（缺 " + k + "）");
        out.set(k, arith(op, va, *vb, line, col));
      }
      for (auto& [k, vb] : rc->items)
        if (!lc->find(k))
          throw CompileError("eval: type error: 组合运算的键集合不一致（多 " + k + "）");
    } else {
      for (auto& [k, va] : lc->items) out.set(k, arith(op, va, b, line, col));
    }
    return makeVal(std::move(out));
  }
  if (auto* rc = std::get_if<CombV>(&b->v)) {
    CombV out;
    for (auto& [k, vb] : rc->items) out.set(k, arith(op, a, vb, line, col));
    return makeVal(std::move(out));
  }

  if (isEmpty(a) || isEmpty(b)) return emptyVal();

  // 编译模式 + 符号操作数：发射 IR 指令
  if (ir_ && (std::holds_alternative<IrRef>(a->v) ||
              std::holds_alternative<IrRef>(b->v)))
    return arithIR(op, a, b, line, col);

  if (isNum(a) && isNum(b)) {
    bool bothInt = std::holds_alternative<long long>(a->v) &&
                   std::holds_alternative<long long>(b->v);
    if (bothInt) {
      long long x = std::get<long long>(a->v), y = std::get<long long>(b->v);
      switch (op) {
      case TokenKind::Plus: return intVal(x + y);
      case TokenKind::Minus: return intVal(x - y);
      case TokenKind::Star: return intVal(x * y);
      case TokenKind::Slash:
        if (y == 0) return emptyVal();
        if (x % y == 0) return intVal(x / y);
        return floatVal(static_cast<double>(x) / static_cast<double>(y));
      case TokenKind::Percent:
        if (y == 0) return emptyVal();
        return intVal(x % y);
      default: break;
      }
    }
    double x = asDouble(a), y = asDouble(b);
    switch (op) {
    case TokenKind::Plus: return floatVal(x + y);
    case TokenKind::Minus: return floatVal(x - y);
    case TokenKind::Star: return floatVal(x * y);
    case TokenKind::Slash:
      if (y == 0.0) return emptyVal();
      return floatVal(x / y);
    case TokenKind::Percent: return floatVal(std::fmod(x, y));
    default: break;
    }
  }

  if (op == TokenKind::Plus) {
    if (auto* x = std::get_if<std::string>(&a->v))
      if (auto* y = std::get_if<std::string>(&b->v)) return strVal(*x + *y);
    // String = Char[]：字符串与字符可以互相拼接
    if (auto* x = std::get_if<std::string>(&a->v))
      if (auto* y = std::get_if<char>(&b->v)) return strVal(*x + *y);
    if (auto* x = std::get_if<char>(&a->v))
      if (auto* y = std::get_if<std::string>(&b->v)) return strVal(*x + *y);
    if (auto* x = std::get_if<ArrayV>(&a->v))
      if (auto* y = std::get_if<ArrayV>(&b->v)) {
        g_stats.arrCopies += x->items.size() + y->items.size();
        ArrayV out = *x;
        out.items.insert(out.items.end(), y->items.begin(), y->items.end());
        return makeVal(std::move(out));
      }
  }
  return emptyVal(); // 未定义运算域 → {}
}

V Evaluator::compare(TokenKind op, const V& a, const V& b, std::size_t line,
                     std::size_t col) {
  // 编译模式 + 符号操作数：发射 IR 指令
  if (ir_ && (std::holds_alternative<IrRef>(a->v) ||
              std::holds_alternative<IrRef>(b->v)))
    return compareIR(op, a, b, line, col);

  auto cmp3 = [&](int c) -> V {
    switch (op) {
    case TokenKind::Lt: return boolVal(c < 0);
    case TokenKind::Gt: return boolVal(c > 0);
    case TokenKind::Le: return boolVal(c <= 0);
    case TokenKind::Ge: return boolVal(c >= 0);
    case TokenKind::Spaceship: return intVal(c);
    default: return emptyVal();
    }
  };
  if (isNum(a) && isNum(b)) {
    double x = asDouble(a), y = asDouble(b);
    return cmp3(x < y ? -1 : x > y ? 1 : 0);
  }
  if (auto* x = std::get_if<char>(&a->v))
    if (auto* y = std::get_if<char>(&b->v))
      return cmp3(*x < *y ? -1 : *x > *y ? 1 : 0);
  if (auto* x = std::get_if<std::string>(&a->v))
    if (auto* y = std::get_if<std::string>(&b->v))
      return cmp3(*x < *y ? -1 : *x > *y ? 1 : 0);
  return emptyVal();
}

V Evaluator::callValue(const V& fn, std::vector<V> args, std::size_t line,
                       std::size_t col) {
  if (isEmpty(fn)) return emptyVal(); // 调用 {} 得 {}
  auto* f = std::get_if<FuncV>(&fn->v);
  if (!f)
    failAt(line, col, "type error: 调用非函数");
  if (f->isNative) return callNative(*f, args, line, col);

  const ast::Lambda* lam = f->lambda;
  for (auto& p : lam->params)
    if (p.pack != ast::Pack::None)
      failAt(line, col, "seed 不支持参数包 ... / ....");
  if (lam->params.size() != args.size())
    failAt(line, col, "type error: 参数数量不匹配（期望 " +
                          std::to_string(lam->params.size()) + "，实际 " +
                          std::to_string(args.size()) + "）");

  // 编译模式 + 符号实参：把闭包编译为 LLVM 函数（单态化，按类型签名缓存）
  if (ir_) {
    bool symbolic = false;
    for (auto& a : args)
      if (std::holds_alternative<IrRef>(a->v)) symbolic = true;
    if (symbolic) return compileOrCall(*f, args, line, col);
  }

  auto child = std::make_shared<Env>();
  child->parent = f->env;
  for (std::size_t i = 0; i < lam->params.size(); ++i) {
    const ast::Param& p = lam->params[i];
    if (p.extractAll) {
      // 全提取解构参数 ({...})
      auto* comb = std::get_if<CombV>(&args[i]->v);
      if (!comb)
        failAt(line, col, "type error: 解构参数要求组合实参");
      for (auto& [k, item] : comb->items) child->define(k, item);
      continue;
    }
    if (!p.keys.empty()) {
      // 组合解构参数 ({x, y})
      auto* comb = std::get_if<CombV>(&args[i]->v);
      if (!comb)
        failAt(line, col, "type error: 解构参数要求组合实参");
      for (auto& k : p.keys) {
        const V* item = comb->find(k);
        child->define(k, item ? *item : emptyVal());
      }
      continue;
    }
    if (p.category) {
      CatPtr cat = tryEvalCat(*p.category, child);
      if (cat && !matchCat(args[i], cat))
        failAt(line, col, "type error: 实参不属于形参范畴（参数 " + p.name + "）");
    }
    child->define(p.name, args[i]);
  }
  return eval(*lam->body, child);
}

CatPtr Evaluator::evalCat(const ast::Expr& e, const EnvPtr& env) {
  V v = eval(e, env);
  auto* c = std::get_if<CatPtr>(&v->v);
  if (!c) failAt(e.line, e.col, "type error: 该表达式不是范畴");
  return *c;
}

CatPtr Evaluator::tryEvalCat(const ast::Expr& e, const EnvPtr& env) {
  V v = eval(e, env);
  auto* c = std::get_if<CatPtr>(&v->v);
  if (!c) return nullptr; // 例如未绑定的泛型参数 T：跳过运行时检查
  return *c;
}

bool Evaluator::matchCat(const V& v, const CatPtr& c) {
  // {} 只匹配 Nothing
  if (auto* b = std::get_if<CatV::Builtin>(&c->v)) {
    const std::string& n = b->name;
    if (n == "Nothing") return isEmpty(v);
    if (n == "Empty") return false;
    if (isEmpty(v)) return false;
    if (n == "Int") return std::holds_alternative<long long>(v->v);
    if (n == "Float") return std::holds_alternative<double>(v->v);
    if (n == "Char") return std::holds_alternative<char>(v->v);
    if (n == "Bool") return std::holds_alternative<bool>(v->v);
    if (n == "String") return std::holds_alternative<std::string>(v->v);
    if (n == "Function") return std::holds_alternative<FuncV>(v->v);
    if (n == "Set") return std::holds_alternative<CatPtr>(v->v);
    if (n == "Anything" || n == "Any" || n == "Something" || n == "Sth")
      return true;
    return false; // 未知内建范畴
  }
  if (isEmpty(v)) return false;
  if (auto* e = std::get_if<CatV::Enum>(&c->v)) {
    for (auto& item : e->values)
      if (valuesEqual(v, item)) return true;
    return false;
  }
  if (auto* comb = std::get_if<CatV::Comb>(&c->v)) {
    auto* vc = std::get_if<CombV>(&v->v);
    if (!vc) return false;
    for (auto& [k, cat] : comb->fields) {
      const V* item = vc->find(k);
      if (!item || !matchCat(*item, cat)) return false;
    }
    return true; // 多出的键不影响
  }
  if (auto* u = std::get_if<CatV::Union>(&c->v))
    return matchCat(v, u->a) || matchCat(v, u->b);
  if (auto* i = std::get_if<CatV::Inter>(&c->v))
    return matchCat(v, i->a) && matchCat(v, i->b);
  if (auto* fc = std::get_if<CatV::Func>(&c->v)) {
    auto* vf = std::get_if<FuncV>(&v->v);
    if (!vf || vf->isNative || !vf->lambda) return false;
    return vf->lambda->params.size() == fc->params.size();
  }
  return false;
}

V Evaluator::callNative(const FuncV& f, std::vector<V>& args, std::size_t line,
                        std::size_t col) {
  const Native n = f.native;
  auto need = [&](std::size_t count) {
    if (args.size() != count)
      failAt(line, col, std::string("type error: ") + nativeName(n) + " 期望 " +
                            std::to_string(count) + " 个参数");
  };
  auto asArray = [&](const V& v) -> const ArrayV* {
    return std::get_if<ArrayV>(&v->v);
  };
  auto asInt = [&](const V& v) -> const long long* {
    return std::get_if<long long>(&v->v);
  };

  switch (n) {
  case Native::ArrayAt: {
    need(2);
    auto* arr = asArray(args[0]);
    auto* i = asInt(args[1]);
    if (!arr || !i) return emptyVal();
    if (*i < 0 || static_cast<std::size_t>(*i) >= arr->items.size())
      return emptyVal();
    return arr->items[static_cast<std::size_t>(*i)];
  }
  case Native::ArrayModify: {
    need(3);
    auto* arr = asArray(args[0]);
    auto* i = asInt(args[1]);
    if (!arr || !i || *i < 0 || static_cast<std::size_t>(*i) >= arr->items.size())
      return emptyVal();
    ArrayV out = *arr;
    out.items[static_cast<std::size_t>(*i)] = args[2];
    return makeVal(std::move(out));
  }
  case Native::ArrayLength: {
    need(1);
    if (auto* arr = asArray(args[0]))
      return intVal(static_cast<long long>(arr->items.size()));
    if (auto* s = std::get_if<std::string>(&args[0]->v))
      return intVal(static_cast<long long>(s->size()));
    return emptyVal();
  }
  case Native::ArrayConcat: {
    ArrayV out;
    for (auto& a : args) {
      auto* arr = asArray(a);
      if (!arr) return emptyVal();
      out.items.insert(out.items.end(), arr->items.begin(), arr->items.end());
    }
    return makeVal(std::move(out));
  }
  case Native::ArrayMap: {
    need(2);
    auto* arr = asArray(args[0]);
    if (!arr) return emptyVal();
    ArrayV out;
    for (auto& item : arr->items)
      out.items.push_back(callValue(args[1], {item}, line, col));
    return makeVal(std::move(out));
  }
  case Native::ArrayFilter: {
    need(2);
    auto* arr = asArray(args[0]);
    if (!arr) return emptyVal();
    ArrayV out;
    for (auto& item : arr->items)
      if (truthy(callValue(args[1], {item}, line, col))) out.items.push_back(item);
    return makeVal(std::move(out));
  }
  case Native::ArrayFold: {
    need(3);
    auto* arr = asArray(args[0]);
    if (!arr) return emptyVal();
    V acc = args[1];
    for (auto& item : arr->items) acc = callValue(args[2], {acc, item}, line, col);
    return acc;
  }
  case Native::Str: {
    need(1);
    const V& v = args[0];
    if (auto* s = std::get_if<std::string>(&v->v)) return strVal(*s);
    if (auto* i = std::get_if<long long>(&v->v)) return strVal(std::to_string(*i));
    if (auto* d = std::get_if<double>(&v->v)) return strVal(fmtDouble(*d));
    if (auto* c = std::get_if<char>(&v->v)) return strVal(std::string(1, *c));
    if (auto* b = std::get_if<bool>(&v->v)) return strVal(*b ? "true" : "false");
    failAt(line, col, "type error: str 不支持该类型的值");
  }
  case Native::Code: {
    need(1);
    if (auto* c = std::get_if<char>(&args[0]->v))
      return intVal(static_cast<long long>(static_cast<unsigned char>(*c)));
    failAt(line, col, "type error: code 的参数必须是字符");
  }
  case Native::Import: {
    need(1);
    auto* name = std::get_if<std::string>(&args[0]->v);
    if (!name) failAt(line, col, "import 的参数必须是字符串字面量");
    // 模块组合：import("os") 返回 { os = <世界令牌> }
    if (*name == "os") {
      CombV mod;
      mod.items = {{"os", osComb()}};
      return makeVal(std::move(mod));
    }
    failAt(line, col,
           "未知模块: " + *name + "（HAM 4.0 技术路线为 LLVM IR，cl 已废弃）");
  }
  case Native::OsOutput: {
    need(1);
    if (ir_) {
      emitPrint(args[0], line, col);
    } else {
      // eval 模式：真实输出（字符串不带引号）
      if (auto* s = std::get_if<std::string>(&args[0]->v))
        std::cout << *s << std::flush;
      else if (auto* i = std::get_if<long long>(&args[0]->v))
        std::cout << *i << std::flush;
      else if (auto* d = std::get_if<double>(&args[0]->v))
        std::cout << *d << std::flush;
      else if (auto* c = std::get_if<char>(&args[0]->v))
        std::cout << *c << std::flush;
      else
        failAt(line, col, "os.output 不支持该类型的值");
    }
    return advanceToken(f, emptyVal(), line, col);
  }
  case Native::OsInput: {
    need(0);
    V val;
    if (ir_) {
      ir_->needScanf();
      ir_->emitValue("call i32 (ptr, ...) @scanf(ptr @.scanf.fmt, ptr @inbuf)");
      val = makeVal(IrRef{"@inbuf", IrTy::Ptr});
    } else {
      std::string s;
      std::getline(std::cin, s);
      val = strVal(std::move(s));
    }
    return advanceToken(f, std::move(val), line, col);
  }
  case Native::OsInputInt: {
    need(0);
    V val;
    if (ir_) {
      ir_->needScanfInt();
      ir_->emitValue(
          "call i32 (ptr, ...) @scanf(ptr @.scanf.fmt.d, ptr @inbuf.d)");
      val = makeVal(IrRef{ir_->emitValue("load i64, ptr @inbuf.d"), IrTy::I64});
    } else {
      long long x = 0;
      std::cin >> x;
      val = intVal(x);
    }
    return advanceToken(f, std::move(val), line, col);
  }
  case Native::OsReadFile: {
    need(1);
    auto* path = std::get_if<std::string>(&args[0]->v);
    if (!path)
      failAt(line, col, "type error: os.readFile 的参数必须是字符串路径");
    if (ir_) failAt(line, col, "seed: 编译模式暂不支持文件神谕");
    std::ifstream in(*path, std::ios::binary);
    V val = emptyVal();
    if (in) {
      std::ostringstream ss;
      ss << in.rdbuf();
      val = strVal(ss.str());
    }
    return advanceToken(f, std::move(val), line, col);
  }
  case Native::OsWriteFile: {
    need(2);
    auto* path = std::get_if<std::string>(&args[0]->v);
    auto* content = std::get_if<std::string>(&args[1]->v);
    if (!path || !content)
      failAt(line, col,
             "type error: os.writeFile 的参数必须是（路径, 内容）两个字符串");
    if (ir_) failAt(line, col, "seed: 编译模式暂不支持文件神谕");
    std::ofstream out(*path, std::ios::binary | std::ios::trunc);
    if (!out) failAt(line, col, "os.writeFile 无法打开文件: " + *path);
    out << *content;
    return advanceToken(f, emptyVal(), line, col);
  }
  case Native::OsRandom: {
    need(0);
    V val;
    if (ir_) {
      ir_->needRand();
      std::string r = ir_->emitValue("call i32 @rand()");
      val = makeVal(IrRef{ir_->emitValue("sext i32 " + r + " to i64"), IrTy::I64});
    } else {
      val = intVal(std::rand());
    }
    return advanceToken(f, std::move(val), line, col);
  }
  }
  return emptyVal();
}

// ---- 编译模式（IR 建图）----

V Evaluator::emitProgram(const ast::Program& prog, const std::string& entry,
                         IrBuilder& ir) {
  ir_ = &ir;
  compileEnv_ = rootEnv();
  for (const auto& decl : prog.decls) {
    if (decl.extractAll) {
      dynPatterns_.push_back(&decl);
    } else if (!decl.pattern.empty()) {
      for (const auto& key : decl.pattern) lazyDecls_[key].push_back(&decl);
    } else {
      lazyDecls_[decl.name].push_back(&decl);
    }
  }
  V entryV = lookupLazy(entry);
  if (!entryV)
    throw CompileError("eval: 找不到入口 '" + entry + "'");
  return entryV;
}

V Evaluator::lookupLazy(const std::string& name) {
  auto it = lazyDecls_.find(name);
  if (it == lazyDecls_.end() || it->second.empty()) {
    // 全提取声明的键静态未知：未命中时按声明顺序强制一次后重查
    if (!dynPatterns_.empty()) {
      auto pending = std::move(dynPatterns_);
      dynPatterns_.clear();
      for (auto* d : pending) {
        V v = eval(*d->value, compileEnv_);
        auto* comb = std::get_if<CombV>(&v->v);
        if (!comb)
          failAt(d->line, d->col,
                 "type error: 全提取声明的右侧须为编译期可求值的组合");
        for (auto& [k, item] : comb->items) {
          compileEnv_->define(k, item);
          dynNames_.insert(k);
        }
      }
      it = lazyDecls_.find(name);
    }
    if (it == lazyDecls_.end() || it->second.empty()) {
      if (dynNames_.count(name)) return compileEnv_->lookup(name);
      return nullptr;
    }
  }
  // 弹出最新声明：右侧表达式中的同名引用自然落到更早的声明上（覆写语义）
  const ast::Decl* d = it->second.back();
  it->second.pop_back();
  if (it->second.empty()) lazyDecls_.erase(it);

  if (!d->pattern.empty()) {
    V v = eval(*d->value, compileEnv_);
    auto* comb = std::get_if<CombV>(&v->v);
    if (!comb)
      failAt(d->line, d->col, "type error: 提取声明的右侧不是组合");
    for (const auto& key : d->pattern) {
      const V* item = comb->find(key);
      compileEnv_->define(key, item ? *item : emptyVal());
    }
    return compileEnv_->lookup(name);
  }
  if (d->recursive) compileEnv_->define(name, emptyVal());
  V v = eval(*d->value, compileEnv_);
  compileEnv_->define(name, v);
  return v;
}

V Evaluator::osComb() {
  CombV os;
  os.items = {{"output", nativeFn(Native::OsOutput)},
              {"input", nativeFn(Native::OsInput)},
              {"inputInt", nativeFn(Native::OsInputInt)},
              {"random", nativeFn(Native::OsRandom)},
              {"readFile", nativeFn(Native::OsReadFile)},
              {"writeFile", nativeFn(Native::OsWriteFile)},
              {"value", emptyVal()}};
  return makeVal(std::move(os));
}

V Evaluator::advanceToken(const FuncV& f, V value, std::size_t line,
                          std::size_t col) {
  if (!f.capture)
    failAt(line, col, "神谕函数必须从世界令牌上投影调用");
  auto* comb = std::get_if<CombV>(&f.capture->v);
  if (!comb) failAt(line, col, "世界令牌必须是组合");
  CombV out = *comb;
  // value 键允许为 {}，故不走 CombV::set（set 会删除空值键）
  bool found = false;
  for (auto& [k, item] : out.items)
    if (k == "value") {
      item = value;
      found = true;
    }
  if (!found) out.items.emplace_back("value", std::move(value));
  return makeVal(std::move(out));
}

namespace {

// double 的 IR 字面量格式：必须含小数点或指数
std::string fmtDouble(double x) {
  char buf[40];
  std::snprintf(buf, sizeof(buf), "%.17g", x);
  std::string s = buf;
  if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
      s.find("inf") == std::string::npos && s.find("nan") == std::string::npos)
    s += ".0";
  return s;
}

} // namespace

Evaluator::Opnd Evaluator::toOpnd(const V& v, std::size_t line, std::size_t col) {
  if (auto* i = std::get_if<long long>(&v->v))
    return {std::to_string(*i), IrTy::I64};
  if (auto* d = std::get_if<double>(&v->v)) return {fmtDouble(*d), IrTy::Double};
  if (auto* b = std::get_if<bool>(&v->v)) return {*b ? "1" : "0", IrTy::I1};
  if (auto* c = std::get_if<char>(&v->v))
    return {std::to_string(static_cast<int>(*c)), IrTy::I8};
  if (auto* s = std::get_if<std::string>(&v->v))
    return {ir_->addGlobalString(*s), IrTy::Ptr};
  if (auto* r = std::get_if<IrRef>(&v->v)) return {r->name, r->ty};
  failAt(line, col, "seed: 该值无法参与运行时运算");
}

Evaluator::Opnd Evaluator::promote(Opnd a, IrTy ty) {
  if (a.ty == ty) return a;
  if (a.ty == IrTy::I64 && ty == IrTy::Double) {
    // 常量直接重写为 double 字面量；符号值 sitofp
    if (a.text.find_first_not_of("-0123456789") == std::string::npos)
      return {fmtDouble(std::stod(a.text)), ty};
    return {ir_->emitValue("sitofp i64 " + a.text + " to double"), ty};
  }
  if ((a.ty == IrTy::I8 || a.ty == IrTy::I1) && ty == IrTy::I64)
    return {ir_->emitValue("zext " + std::string(irTyName(a.ty)) + " " + a.text +
                           " to i64"),
            ty};
  return a;
}

V Evaluator::arithIR(TokenKind op, const V& a, const V& b, std::size_t line,
                     std::size_t col) {
  // 叶子发射器：组合广播已在 arith 中递归展开，到达这里的必是标量
  Opnd x = toOpnd(a, line, col);
  Opnd y = toOpnd(b, line, col);
  if (x.ty == IrTy::Ptr || y.ty == IrTy::Ptr)
    failAt(line, col, "seed: 暂不支持运行时字符串拼接（留给运行库）");
  if (x.ty == IrTy::I1 || y.ty == IrTy::I1)
    failAt(line, col, "type error: 布尔值不参与算术运算");

  IrTy ty = (x.ty == IrTy::Double || y.ty == IrTy::Double) ? IrTy::Double : IrTy::I64;
  x = promote(x, ty);
  y = promote(y, ty);
  bool isFloat = ty == IrTy::Double;
  std::string instr;
  switch (op) {
  case TokenKind::Plus: instr = isFloat ? "fadd" : "add"; break;
  case TokenKind::Minus: instr = isFloat ? "fsub" : "sub"; break;
  case TokenKind::Star: instr = isFloat ? "fmul" : "mul"; break;
  case TokenKind::Slash: instr = isFloat ? "fdiv" : "sdiv"; break;
  case TokenKind::Percent: instr = isFloat ? "frem" : "srem"; break;
  default: failAt(line, col, "internal: 非算术运算符进入 arithIR");
  }
  return makeVal(IrRef{ir_->emitValue(instr + " " + irTyName(ty) + " " + x.text +
                                      ", " + y.text),
                       ty});
}

V Evaluator::compareIR(TokenKind op, const V& a, const V& b, std::size_t line,
                       std::size_t col) {
  Opnd x = toOpnd(a, line, col);
  Opnd y = toOpnd(b, line, col);
  if (x.ty == IrTy::Ptr || y.ty == IrTy::Ptr)
    failAt(line, col, "seed: 暂不支持运行时字符串比较");
  IrTy ty = (x.ty == IrTy::Double || y.ty == IrTy::Double) ? IrTy::Double : IrTy::I64;
  x = promote(x, ty);
  y = promote(y, ty);
  bool isFloat = ty == IrTy::Double;
  std::string pred;
  switch (op) {
  case TokenKind::Lt: pred = isFloat ? "olt" : "slt"; break;
  case TokenKind::Gt: pred = isFloat ? "ogt" : "sgt"; break;
  case TokenKind::Le: pred = isFloat ? "ole" : "sle"; break;
  case TokenKind::Ge: pred = isFloat ? "oge" : "sge"; break;
  default: break;
  }
  std::string tyName = irTyName(ty);
  if (op != TokenKind::Spaceship) {
    std::string instr = (isFloat ? "fcmp " : "icmp ") + pred;
    return makeVal(IrRef{ir_->emitValue(instr + " " + tyName + " " + x.text + ", " +
                                        y.text),
                         IrTy::I1});
  }
  // <=>：两次比较 + 两次 select
  std::string lt = ir_->emitValue(std::string(isFloat ? "fcmp olt " : "icmp slt ") +
                                  tyName + " " + x.text + ", " + y.text);
  std::string gt = ir_->emitValue(std::string(isFloat ? "fcmp ogt " : "icmp sgt ") +
                                  tyName + " " + x.text + ", " + y.text);
  std::string s = ir_->emitValue("select i1 " + gt + ", i64 1, i64 0");
  return makeVal(IrRef{ir_->emitValue("select i1 " + lt + ", i64 -1, i64 " + s),
                       IrTy::I64});
}

V Evaluator::logicIR(TokenKind op, const V& a, const V& b, std::size_t line,
                     std::size_t col) {
  std::string x = condToI1(a, line, col);
  std::string y = condToI1(b, line, col);
  return makeVal(IrRef{ir_->emitValue(std::string(op == TokenKind::AndAnd ? "and" : "or") +
                                      " i1 " + x + ", " + y),
                       IrTy::I1});
}

std::string Evaluator::condToI1(const V& v, std::size_t line, std::size_t col) {
  Opnd o = toOpnd(v, line, col);
  if (o.ty == IrTy::I1) return o.text;
  if (o.ty == IrTy::I64)
    return ir_->emitValue("icmp ne i64 " + o.text + ", 0");
  failAt(line, col, "type error: 条件须为 Bool 或 Int");
}

V Evaluator::branchIf(const ast::If& node, const std::string& condName,
                      const EnvPtr& env) {
  std::string thenL = ir_->freshLabel("then");
  std::string elseL = ir_->freshLabel("else");
  std::string mergeL = ir_->freshLabel("merge");
  ir_->emit("br i1 " + condName + ", label %" + thenL + ", label %" + elseL);
  ir_->beginBlock(thenL);
  V tv = eval(*node.then, env);
  std::string thenEnd = ir_->curLabel();
  ir_->br(mergeL);
  ir_->beginBlock(elseL);
  V ev = node.els ? eval(*node.els, env) : emptyVal();
  std::string elseEnd = ir_->curLabel();
  ir_->br(mergeL);
  ir_->beginBlock(mergeL);

  if (isEmpty(tv) && isEmpty(ev)) return emptyVal();
  if (isEmpty(tv) || isEmpty(ev))
    failAt(node.then->line, node.then->col,
           "seed: 符号条件下某分支为 {}，无法合并控制流");
  Opnd x = toOpnd(tv, node.then->line, node.then->col);
  Opnd y = toOpnd(ev, node.then->line, node.then->col);
  if (x.ty != y.ty) {
    if ((x.ty == IrTy::I64 && y.ty == IrTy::Double) ||
        (x.ty == IrTy::Double && y.ty == IrTy::I64)) {
      x = promote(x, IrTy::Double);
      y = promote(y, IrTy::Double);
    } else {
      failAt(node.then->line, node.then->col,
             "type error: if 两个分支的值类型不一致");
    }
  }
  return makeVal(IrRef{ir_->emitValue(std::string("phi ") + irTyName(x.ty) + " [ " +
                                      x.text + ", %" + thenEnd + " ], [ " + y.text +
                                      ", %" + elseEnd + " ]"),
                       x.ty});
}

IrTy Evaluator::catToTy(const CatPtr& c, std::size_t line, std::size_t col) {
  if (auto* b = std::get_if<CatV::Builtin>(&c->v)) {
    if (b->name == "Int") return IrTy::I64;
    if (b->name == "Float") return IrTy::Double;
    if (b->name == "Bool") return IrTy::I1;
    if (b->name == "Char") return IrTy::I8;
    if (b->name == "String") return IrTy::Ptr;
  }
  failAt(line, col,
         "seed: 函数编译只支持标量范畴标注（Int/Float/Bool/Char/String）");
}

V Evaluator::compileOrCall(const FuncV& f, std::vector<V>& args, std::size_t line,
                           std::size_t col) {
  const ast::Lambda* lam = f.lambda;

  // 单态化签名 = 实参的 IR 类型序列（常量实参同样提升为形参）
  std::vector<Opnd> opnds;
  std::string sig;
  for (auto& a : args) {
    Opnd o = toOpnd(a, line, col);
    sig += irTyName(o.ty);
    sig += ';';
    opnds.push_back(std::move(o));
  }
  auto key = std::make_pair(lam, sig);

  auto emitCall = [&](const CompiledFn& cf) -> V {
    std::string callArgs;
    for (std::size_t i = 0; i < opnds.size(); ++i) {
      if (i) callArgs += ", ";
      Opnd o = promote(opnds[i], cf.paramTys[i]);
      callArgs += std::string(irTyName(cf.paramTys[i])) + " " + o.text;
    }
    std::string r = ir_->emitValue("call " + std::string(irTyName(cf.retTy)) + " @" +
                                   cf.name + "(" + callArgs + ")");
    return makeVal(IrRef{r, cf.retTy});
  };

  auto it = compiled_.find(key);
  if (it != compiled_.end()) {
    if (!it->second.retKnown)
      failAt(line, col,
             "type error: 递归函数需要 -> 返回值类型标注（seed 不做返回类型推断）");
    return emitCall(it->second); // 已编译，或编译中 = 递归回边
  }

  // 返回类型：优先 -> 标注；无标注则取函数体类型（但函数体不可发生递归调用）
  IrTy retTy = IrTy::I64;
  bool retKnown = false;
  if (lam->retCat) {
    retTy = catToTy(evalCat(*lam->retCat, f.env), line, col);
    retKnown = true;
  }

  std::string name = "ham_" + std::to_string(fnCounter_++);
  std::vector<IrTy> paramTys;
  for (auto& o : opnds) paramTys.push_back(o.ty);
  // 先注册再编译函数体：体内对同一 (lambda, 签名) 的调用命中上表，发射递归 call
  compiled_.emplace(key, CompiledFn{name, retTy, paramTys, retKnown});

  std::vector<std::pair<IrTy, std::string>> params;
  for (std::size_t i = 0; i < lam->params.size(); ++i)
    params.emplace_back(paramTys[i], "%" + lam->params[i].name);
  ir_->beginFunction(name, std::move(params));

  auto child = std::make_shared<Env>();
  child->parent = f.env;
  for (std::size_t i = 0; i < lam->params.size(); ++i) {
    const ast::Param& p = lam->params[i];
    if (!p.keys.empty() || p.extractAll)
      failAt(line, col, "seed: 解构参数不支持编译为 LLVM 函数");
    if (p.category) {
      CatPtr cat = tryEvalCat(*p.category, child);
      if (cat) {
        auto* b = std::get_if<CatV::Builtin>(&cat->v);
        bool unconstrained = b && (b->name == "Anything" || b->name == "Any" ||
                                   b->name == "Something" || b->name == "Sth");
        if (!unconstrained) {
          IrTy dt = catToTy(cat, line, col);
          if (dt != paramTys[i] &&
              !(dt == IrTy::Double && paramTys[i] == IrTy::I64))
            failAt(line, col,
                   "type error: 实参类型与形参范畴不符（参数 " + p.name + "）");
        }
      }
    }
    child->define(p.name, makeVal(IrRef{"%" + p.name, paramTys[i]}));
  }

  V body = eval(*lam->body, child);
  Opnd res = toOpnd(body, line, col);

  CompiledFn& cf = compiled_.at(key);
  if (!cf.retKnown) {
    cf.retTy = res.ty;
    cf.retKnown = true;
  } else {
    res = promote(res, cf.retTy);
    if (res.ty != cf.retTy)
      failAt(line, col, "type error: 函数体类型与 -> 返回值标注不符");
  }
  ir_->ret(cf.retTy, res.text);
  ir_->endFunction(cf.retTy);
  return emitCall(cf);
}

void Evaluator::emitPrint(const V& v, std::size_t line, std::size_t col) {
  ir_->needPrintf();
  auto call = [&](const std::string& fmtGlobal, const std::string& ty,
                  const std::string& val) {
    // 占用一个 SSA 号：无名调用会挤占隐式编号，导致其后的 %N 编号错位
    ir_->emitValue("call i32 (ptr, ...) @printf(ptr " + fmtGlobal + ", " + ty +
                   " " + val + ")");
  };
  if (auto* s = std::get_if<std::string>(&v->v)) {
    call("@.fmt.s", "ptr", ir_->addGlobalString(*s));
    return;
  }
  if (auto* r = std::get_if<IrRef>(&v->v)) {
    if (r->ty == IrTy::Ptr) {
      call("@.fmt.s", "ptr", r->name);
      return;
    }
    if (r->ty == IrTy::I64) {
      call("@.fmt.d", "i64", r->name);
      return;
    }
    if (r->ty == IrTy::Double) {
      call("@.fmt.f", "double", r->name);
      return;
    }
    if (r->ty == IrTy::I8) {
      std::string w = ir_->emitValue("zext i8 " + r->name + " to i32");
      call("@.fmt.c", "i32", w);
      return;
    }
    if (r->ty == IrTy::I1) {
      std::string w = ir_->emitValue("zext i1 " + r->name + " to i32");
      call("@.fmt.d32", "i32", w);
      return;
    }
  }
  if (auto* i = std::get_if<long long>(&v->v)) {
    call("@.fmt.d", "i64", std::to_string(*i));
    return;
  }
  if (auto* d = std::get_if<double>(&v->v)) {
    call("@.fmt.f", "double", fmtDouble(*d));
    return;
  }
  if (auto* c = std::get_if<char>(&v->v)) {
    call("@.fmt.c", "i32", std::to_string(static_cast<int>(*c)));
    return;
  }
  failAt(line, col, "seed: os.output 不支持该类型的值");
}

} // namespace ham
