#include "dump.hpp"
#include "eval.hpp"
#include "ir.hpp"
#include "lexer.hpp"
#include "parser.hpp"

#include <cstdlib>
#include <fstream>
#include <pthread.h>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <variant>

namespace {

std::string readFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw ham::CompileError("cannot open file: " + path);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// ---- 模块系统（0x00 §模块：文件即组合，顶层不允许自由表达式）----
// 文件导入唯一形式：{...} = import ("./x.ham")（全提取，include 语义展开）。
// 每个文件在展开前做闭合检查：文件内引用的每个名字都必须由本文件的键、
// 全提取导入的模块闭包的键、或根环境内建提供（不允许自由变元）。

std::string dirName(const std::string& p) {
  auto pos = p.find_last_of('/');
  return pos == std::string::npos ? "" : p.substr(0, pos);
}

std::string normalizePath(const std::string& p) {
  std::vector<std::string> parts;
  bool abs = !p.empty() && p.front() == '/';
  std::stringstream ss(p);
  std::string seg;
  while (std::getline(ss, seg, '/')) {
    if (seg.empty() || seg == ".") continue;
    if (seg == ".." && !parts.empty() && parts.back() != "..")
      parts.pop_back();
    else
      parts.push_back(seg);
  }
  std::string r = abs ? "/" : "";
  for (std::size_t i = 0; i < parts.size(); ++i)
    r += (i ? "/" : "") + parts[i];
  return r.empty() ? "." : r;
}

std::string joinPath(const std::string& dir, const std::string& p) {
  if (dir.empty() || p.front() == '/') return p;
  return normalizePath(dir + "/" + p);
}

bool endsHam(const std::string& p) {
  return p.size() >= 4 && p.compare(p.size() - 4, 4, ".ham") == 0;
}

// 声明的右侧恰为 import("<字面量>") 时取出路径
bool importCallPath(const ham::ast::Decl& d, std::string& path) {
  if (!d.value) return false;
  auto* call = std::get_if<ham::ast::Call>(&d.value->node);
  if (!call || call->args.size() != 1) return false;
  auto* f = std::get_if<ham::ast::Ident>(&call->func->node);
  if (!f || f->name != "import") return false;
  auto* s = std::get_if<ham::ast::StrLit>(&call->args[0]->node);
  if (!s) return false;
  path = s->v;
  return true;
}

void loadModuleGraph(const std::string& full,
                     std::map<std::string, ham::ast::Program>& progs) {
  if (progs.count(full)) return;
  ham::Lexer lex(readFile(full));
  auto prog = ham::Parser(lex.tokenize()).parseProgram();
  std::vector<std::string> imps;
  for (auto& d : prog.decls) {
    std::string p;
    if (importCallPath(d, p) && endsHam(p)) {
      if (!d.extractAll)
        throw ham::CompileError(
            "文件模块导入须用 {...} 全提取（0x00 §模块）: " + p);
      imps.push_back(joinPath(dirName(full), p));
    }
  }
  progs.emplace(full, std::move(prog));
  for (auto& i : imps) loadModuleGraph(i, progs);
}

// 文件自有键：普通声明名 + 键提取模式 + 神谕全提取（os/unsafe）的已知键
std::set<std::string> ownKeysOf(const ham::ast::Program& prog) {
  std::set<std::string> keys;
  for (auto& d : prog.decls) {
    if (d.extractAll) {
      std::string p;
      if (importCallPath(d, p)) {
        if (p == "os") keys.insert("os");
        else if (p == "unsafe") keys.insert("u");
      }
      // 其余右侧的键静态未知（v0：不参与闭合检查作用域）
      continue;
    }
    for (auto& k : d.pattern) keys.insert(k);
    if (!d.name.empty()) keys.insert(d.name);
  }
  return keys;
}

const std::set<std::string>& builtinsScope() {
  static const std::set<std::string> kBuiltins = {
      "Int",   "Float",  "Char",   "Bool",  "String", "Nothing", "Anything",
      "Any",   "Something", "Sth",  "Empty", "Function", "Set",   "Array",
      "Num",   "import", "str",   "code"};
  return kBuiltins;
}

struct FvScope {
  std::set<std::string> names;
  const FvScope* parent = nullptr;
};

bool fvBound(const FvScope* sc, const std::string& n) {
  for (auto* s = sc; s; s = s->parent)
    if (s->names.count(n)) return true;
  return false;
}

template <class... Ts> struct overloaded : Ts... { using Ts::operator()...; };
template <class... Ts> overloaded(Ts...) -> overloaded<Ts...>;

struct ClosedChecker {
  const std::set<std::string>& fileScope;
  std::vector<std::string> errs;

  void expr(const ham::ast::Expr& e, const FvScope* sc) {
    std::visit(
        overloaded{
            [&](const ham::ast::Ident& n) {
              if (n.name != "_" && !fvBound(sc, n.name) &&
                  !fileScope.count(n.name))
                errs.push_back("  line " + std::to_string(e.line) + ", col " +
                               std::to_string(e.col) + ": 自由变元 '" + n.name +
                               "'");
            },
            [&](const ham::ast::CombLit& c) {
              FvScope inner{{}, sc};
              for (auto& b : c.items) inner.names.insert(b.key);
              for (auto& b : c.items) expr(*b.value, &inner);
            },
            [&](const ham::ast::CombSetLit& c) {
              for (auto& [k, v] : c.items) expr(*v, sc);
            },
            [&](const ham::ast::EnumSetLit& c) {
              for (auto& v : c.items) expr(*v, sc);
            },
            [&](const ham::ast::CondSetLit& c) { expr(*c.pred, sc); },
            [&](const ham::ast::ArrayLit& c) {
              for (auto& v : c.items) expr(*v, sc);
            },
            [&](const ham::ast::StructLit& c) {
              for (auto& v : c.items) expr(*v, sc);
            },
            [&](const ham::ast::Unary& u) { expr(*u.operand, sc); },
            [&](const ham::ast::Binary& b) {
              if (b.op == ham::TokenKind::KwWhere) {
                // lhs where rhs：rhs 组合键约束 lhs
                FvScope inner{{}, sc};
                if (auto* c =
                        std::get_if<ham::ast::CombLit>(&b.rhs->node))
                  for (auto& bind : c->items) inner.names.insert(bind.key);
                expr(*b.rhs, sc);
                expr(*b.lhs, &inner);
              } else {
                expr(*b.lhs, sc);
                expr(*b.rhs, sc);
              }
            },
            [&](const ham::ast::Lambda& l) {
              FvScope inner{{}, sc};
              bool opaque = false;
              for (auto& p : l.params) {
                if (p.extractAll) {
                  // v0：全提取参数的键静态未知，跳过该 lambda 体的闭合检查
                  opaque = true;
                  continue;
                }
                if (!p.name.empty()) inner.names.insert(p.name);
                for (auto& k : p.keys) inner.names.insert(k);
                if (p.category) expr(*p.category, sc);
              }
              if (l.retCat) expr(*l.retCat, sc);
              if (!opaque) expr(*l.body, &inner);
            },
            [&](const ham::ast::Generic& g) {
              for (auto& [n, cat] : g.params)
                if (cat) expr(*cat, sc);
              FvScope inner{{}, sc};
              for (auto& [n, cat] : g.params) inner.names.insert(n);
              expr(*g.body, &inner);
            },
            [&](const ham::ast::Call& c) {
              expr(*c.func, sc);
              for (auto& a : c.args) expr(*a, sc);
            },
            [&](const ham::ast::Project& p) { expr(*p.obj, sc); },
            [&](const ham::ast::Index& i) {
              expr(*i.obj, sc);
              expr(*i.index, sc);
            },
            [&](const ham::ast::If& i) {
              expr(*i.cond, sc);
              expr(*i.then, sc);
              if (i.els) expr(*i.els, sc);
            },
            [&](const ham::ast::Let& l) {
              FvScope inner{{}, sc};
              if (auto* c = std::get_if<ham::ast::CombLit>(&l.comb->node))
                for (auto& b : c->items) inner.names.insert(b.key);
              expr(*l.comb, sc);
              expr(*l.body, &inner);
            },
            [&](const ham::ast::Sugar& s) { expr(*s.inner, sc); },
            [&](const auto&) {},
        },
        e.node);
  }
};

void checkFileClosed(const ham::ast::Program& prog,
                     const std::set<std::string>& scope,
                     const std::string& path) {
  ClosedChecker ck{scope, {}};
  FvScope top{{}, nullptr};
  for (auto& d : prog.decls)
    if (d.value) ck.expr(*d.value, &top);
  if (!ck.errs.empty()) {
    std::string msg = "文件 " + path +
                      " 存在自由变元（0x00：文件即组合，所有键必须立刻定义）:\n";
    // 去重保序
    std::set<std::string> dedup;
    for (auto& e : ck.errs)
      if (dedup.insert(e).second) msg += e + "\n";
    msg += "若名字来自其他模块，用 {...} = import (\"./模块.ham\") 引入";
    throw ham::CompileError(msg);
  }
}

void reachMods(const std::string& full,
               const std::map<std::string, ham::ast::Program>& progs,
               std::set<std::string>& R) {
  if (!R.insert(full).second) return;
  for (auto& d : progs.at(full).decls) {
    std::string p;
    if (d.extractAll && importCallPath(d, p) && endsHam(p))
      reachMods(joinPath(dirName(full), p), progs, R);
  }
}

void checkModuleGraph(const std::map<std::string, ham::ast::Program>& progs) {
  for (auto& [path, prog] : progs) {
    std::set<std::string> R;
    reachMods(path, progs, R);
    std::set<std::string> scope = builtinsScope();
    for (auto& m : R) {
      auto keys = ownKeysOf(progs.at(m));
      scope.insert(keys.begin(), keys.end());
    }
    checkFileClosed(prog, scope, path);
  }
}

ham::ast::Program expandFrom(
    std::map<std::string, ham::ast::Program>& progs, const std::string& full,
    std::set<std::string>& seen) {
  ham::ast::Program out;
  if (!seen.insert(full).second) return out;
  auto prog = std::move(progs.at(full));
  for (auto& d : prog.decls) {
    std::string p;
    if (d.extractAll && importCallPath(d, p) && endsHam(p)) {
      auto sub = expandFrom(progs, joinPath(dirName(full), p), seen);
      for (auto& sd : sub.decls) out.decls.push_back(std::move(sd));
      continue;
    }
    out.decls.push_back(std::move(d));
  }
  return out;
}

// 加载入口的模块闭包：闭合检查后 include 展开（记忆化去重，DFS 前序）
ham::ast::Program loadCheckExpand(const std::string& entry) {
  std::string root = normalizePath(entry);
  std::map<std::string, ham::ast::Program> progs;
  loadModuleGraph(root, progs);
  checkModuleGraph(progs);
  std::set<std::string> seen;
  return expandFrom(progs, root, seen);
}

void printUsage(const char* argv0) {
  std::cerr << "usage: " << argv0 << " <file.ham> [--tokens | --ast | --eval]\n"
            << "       " << argv0
            << " <file.ham> [--entry=<name>] [--emit=<out.ll | ->] [--exe=<out>]\n";
}

} // namespace

int realMain(int argc, char** argv) {
  if (argc < 2) {
    printUsage(argv[0]);
    return 1;
  }

  std::string path = argv[1];
  std::string mode;
  std::string entry = "main";
  std::string emitPath, exePath;
  for (int i = 2; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--tokens" || a == "--ast" || a == "--eval") {
      mode = a;
    } else if (a.rfind("--entry=", 0) == 0) {
      entry = a.substr(8);
    } else if (a.rfind("--emit=", 0) == 0) {
      emitPath = a.substr(7);
    } else if (a.rfind("--exe=", 0) == 0) {
      exePath = a.substr(6);
    } else {
      std::cerr << "unknown option: " << a << "\n";
      printUsage(argv[0]);
      return 1;
    }
  }

  try {
    std::string source = readFile(path);
    ham::Lexer lexer(std::move(source));
    auto tokens = lexer.tokenize();

    if (mode == "--tokens") {
      for (const auto& t : tokens) {
        if (t.kind == ham::TokenKind::EndOfFile) break;
        std::cout << t.line << ":" << t.col << "\t" << ham::tokenKindName(t.kind)
                  << "\t" << t.text << "\n";
      }
      return 0;
    }

    ham::Parser parser(std::move(tokens));
    auto prog = parser.parseProgram();

    if (mode == "--ast") {
      ham::dumpProgram(prog, std::cout);
      return 0;
    }
    if (mode == "--eval") {
      prog = loadCheckExpand(path);
      ham::Evaluator ev;
      auto result = ev.evalProgram(prog);
      if (auto* c = std::get_if<ham::CombV>(&result->v)) {
        for (auto& [k, v] : c->items) {
          std::cout << k << " = ";
          ham::printValue(v, std::cout);
          std::cout << "\n";
        }
      }
      return 0;
    }

    if (!emitPath.empty() || !exePath.empty()) {
      prog = loadCheckExpand(path);
      ham::IrBuilder ir;
      ham::Evaluator ev;
      ev.emitProgram(prog, entry, ir);
      std::string ll = ir.build();
      if (!emitPath.empty()) {
        if (emitPath == "-") {
          std::cout << ll;
        } else {
          std::ofstream out(emitPath);
          if (!out) throw ham::CompileError("cannot write file: " + emitPath);
          out << ll;
        }
      }
      if (!exePath.empty()) {
        std::string llPath =
            (emitPath.empty() || emitPath == "-") ? exePath + ".ll" : emitPath;
        if (emitPath.empty() || emitPath == "-") {
          std::ofstream out(llPath);
          if (!out) throw ham::CompileError("cannot write file: " + llPath);
          out << ll;
        }
        std::string cmd = "clang \"" + llPath + "\" -o \"" + exePath + "\"";
        if (std::system(cmd.c_str()) != 0)
          throw ham::CompileError("clang 链接失败: " + llPath);
      }
      return 0;
    }

    std::cerr << "no mode specified\n";
    printUsage(argv[0]);
    return 1;
  } catch (const ham::CompileError& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
  }
}

namespace {
struct MainArgs {
  int argc;
  char** argv;
  int rc = 1;
};
void* runMain(void* p) {
  auto* a = static_cast<MainArgs*>(p);
  a->rc = realMain(a->argc, a->argv);
  return nullptr;
}
} // namespace

// 主线程栈在 macOS 上限 512MB，不足以支撑解释执行自编译的深度嵌套；
// 改在 12GB 栈的 pthread 上运行（虚拟保留，按触页提交，可用 HAM_EVAL_STACK 覆盖）
int main(int argc, char** argv) {
  size_t stackSize = 12ULL << 30;
  if (const char* s = std::getenv("HAM_EVAL_STACK")) {
    stackSize = static_cast<size_t>(std::strtoull(s, nullptr, 0));
  }
  pthread_attr_t attr;
  if (pthread_attr_init(&attr) == 0) {
    if (pthread_attr_setstacksize(&attr, stackSize) == 0) {
      pthread_t th;
      MainArgs args{argc, argv};
      if (pthread_create(&th, &attr, &runMain, &args) == 0) {
        pthread_join(th, nullptr);
        pthread_attr_destroy(&attr);
        return args.rc;
      }
    }
    pthread_attr_destroy(&attr);
  }
  return realMain(argc, argv);
}
