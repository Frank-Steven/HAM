#include "eval.hpp"

#include "lexer.hpp"

#include <cmath>
#include <functional>
#include <ostream>

namespace ham {

namespace {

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
  }
  return "<native>";
}

} // namespace

bool Evaluator::truthy(const V& v) {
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
  return env;
}

V Evaluator::evalProgram(const ast::Program& prog) {
  EnvPtr top = rootEnv();
  auto result = std::make_shared<Value>();
  CombV out;
  for (const auto& decl : prog.decls) {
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
          return found ? *found : emptyVal();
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
    return arith(op, lhs, rhs);
  case TokenKind::Lt:
  case TokenKind::Gt:
  case TokenKind::Le:
  case TokenKind::Ge:
  case TokenKind::Spaceship:
    return compare(op, lhs, rhs);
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
  case TokenKind::AndAnd:
    return boolVal(truthy(lhs) && truthy(rhs));
  case TokenKind::OrOr:
    return boolVal(truthy(lhs) || truthy(rhs));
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
      if (auto* ba = std::get_if<CatV::Builtin>(&a->v))
        if (auto* bc = std::get_if<CatV::Builtin>(&c->v)) return ba->name == bc->name;
      if (auto* u = std::get_if<CatV::Union>(&c->v))
        return sub(a, u->a) || sub(a, u->b);
      if (auto* u = std::get_if<CatV::Union>(&a->v))
        return sub(u->a, c) && sub(u->b, c);
      if (std::get_if<CatV::Builtin>(&c->v)) {
        const auto& name = std::get<CatV::Builtin>(c->v).name;
        if (name == "Anything" || name == "Any" || name == "Something" ||
            name == "Sth")
          return true;
      }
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

V Evaluator::arith(TokenKind op, const V& a, const V& b) {
  // 组合拆散：逐键参与运算
  if (auto* lc = std::get_if<CombV>(&a->v)) {
    CombV out;
    if (auto* rc = std::get_if<CombV>(&b->v)) {
      for (auto& [k, va] : lc->items) {
        const V* vb = rc->find(k);
        if (!vb)
          throw CompileError("eval: type error: 组合运算的键集合不一致（缺 " + k + "）");
        out.set(k, arith(op, va, *vb));
      }
      for (auto& [k, vb] : rc->items)
        if (!lc->find(k))
          throw CompileError("eval: type error: 组合运算的键集合不一致（多 " + k + "）");
    } else {
      for (auto& [k, va] : lc->items) out.set(k, arith(op, va, b));
    }
    return makeVal(std::move(out));
  }
  if (auto* rc = std::get_if<CombV>(&b->v)) {
    CombV out;
    for (auto& [k, vb] : rc->items) out.set(k, arith(op, a, vb));
    return makeVal(std::move(out));
  }

  if (isEmpty(a) || isEmpty(b)) return emptyVal();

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
    if (auto* x = std::get_if<ArrayV>(&a->v))
      if (auto* y = std::get_if<ArrayV>(&b->v)) {
        ArrayV out = *x;
        out.items.insert(out.items.end(), y->items.begin(), y->items.end());
        return makeVal(std::move(out));
      }
  }
  return emptyVal(); // 未定义运算域 → {}
}

V Evaluator::compare(TokenKind op, const V& a, const V& b) {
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
  if (f->isNative) return callNative(f->native, args, line, col);

  const ast::Lambda* lam = f->lambda;
  for (auto& p : lam->params)
    if (p.pack != ast::Pack::None)
      failAt(line, col, "seed 不支持参数包 ... / ....");
  if (lam->params.size() != args.size())
    failAt(line, col, "type error: 参数数量不匹配（期望 " +
                          std::to_string(lam->params.size()) + "，实际 " +
                          std::to_string(args.size()) + "）");

  auto child = std::make_shared<Env>();
  child->parent = f->env;
  for (std::size_t i = 0; i < lam->params.size(); ++i) {
    const ast::Param& p = lam->params[i];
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

V Evaluator::callNative(Native n, std::vector<V>& args, std::size_t line,
                        std::size_t col) {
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
  }
  return emptyVal();
}

} // namespace ham
