#pragma once

#include "ast.hpp"
#include "ir.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace ham {

struct Value;
using V = std::shared_ptr<Value>;

struct Env;
using EnvPtr = std::shared_ptr<Env>;

// 内建函数（Array API 与神谕）
enum class Native {
  ArrayAt,
  ArrayModify,
  ArrayLength,
  ArrayConcat,
  ArrayMap,
  ArrayFilter,
  ArrayFold,
  Import,
  OsOutput,
  OsInput,
  OsInputInt,
  OsRandom,
  OsReadFile,
  OsWriteFile,
  Str,
  Code,
};

// 组合值：保持插入顺序，覆写时已按键去重
struct CombV {
  std::vector<std::pair<std::string, V>> items;

  const V* find(const std::string& key) const {
    for (const auto& [k, v] : items)
      if (k == key) return &v;
    return nullptr;
  }

  // 覆写或追加；val 为 {} 时删除该键（定义见 Value 之后）
  void set(const std::string& key, V val);
};

struct ArrayV {
  std::vector<V> items;
};

struct FuncV {
  bool isNative = false;
  Native native = Native::ArrayAt;           // 仅 isNative 时有效
  const ast::Lambda* lambda = nullptr;       // 非 native 时有效，指向 Program 持有的 AST
  EnvPtr env;
  V capture; // 神谕函数捕获的宿主组合（世界令牌），可为空
};

// 范畴值
struct CatV;
using CatPtr = std::shared_ptr<CatV>;

struct CatV {
  struct Builtin { std::string name; };                        // Int / Float / ...
  struct Enum { std::vector<V> values; };                      // { 0, 1, 2 }
  struct Comb { std::vector<std::pair<std::string, CatPtr>> fields; }; // { x: Int }
  struct Union { CatPtr a, b; };                               // A | B
  struct Inter { CatPtr a, b; };                               // A & B
  struct Func { std::vector<CatPtr> params; CatPtr ret; };     // (A, B) -> C
  std::variant<Builtin, Enum, Comb, Union, Inter, Func> v;
};

// std::monostate 表示 {}（空组合）；IrRef 表示编译期未知、运行时才有的 SSA 值
struct Value {
  std::variant<std::monostate, long long, double, char, std::string, bool,
               CombV, ArrayV, FuncV, CatPtr, IrRef>
      v;
};

template <class T> V makeVal(T&& x) {
  auto v = std::make_shared<Value>();
  v->v = std::forward<T>(x);
  return v;
}

inline V emptyVal() { return makeVal(std::monostate{}); }
inline V intVal(long long x) { return makeVal(x); }
inline V floatVal(double x) { return makeVal(x); }
inline V charVal(char x) { return makeVal(x); }
inline V strVal(std::string x) { return makeVal(std::move(x)); }
inline V boolVal(bool x) { return makeVal(x); }
inline V catVal(CatV c) { return makeVal(std::make_shared<CatV>(std::move(c))); }
inline V funcVal(FuncV f) { return makeVal(std::move(f)); }
inline V nativeFn(Native n) {
  FuncV f;
  f.isNative = true;
  f.native = n;
  return makeVal(std::move(f));
}

inline bool isEmpty(const V& v) {
  return std::holds_alternative<std::monostate>(v->v);
}

inline void CombV::set(const std::string& key, V val) {
  for (auto it = items.begin(); it != items.end(); ++it) {
    if (it->first == key) {
      if (isEmpty(val)) {
        items.erase(it);
      } else {
        it->second = std::move(val);
      }
      return;
    }
  }
  if (!isEmpty(val)) items.emplace_back(key, std::move(val));
}

struct Env {
  std::unordered_map<std::string, V> vars;
  EnvPtr parent;

  // 沿父链查找；未找到返回 nullptr
  V lookup(const std::string& name) const {
    for (const Env* e = this; e; e = e->parent.get()) {
      auto it = e->vars.find(name);
      if (it != e->vars.end()) return it->second;
    }
    return nullptr;
  }

  void define(const std::string& name, V val) { vars[name] = std::move(val); }
};

} // namespace ham
