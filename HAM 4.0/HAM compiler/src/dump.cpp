#include "dump.hpp"

#include "eval.hpp"

#include <ostream>
#include <string>
#include <type_traits>

namespace ham {

namespace {

void indent(std::ostream& os, int n) {
  for (int i = 0; i < n; ++i) os << "  ";
}

void dumpParam(const ast::Param& p, std::ostream& os, int ind);

void dumpExpr(const ast::Expr& e, std::ostream& os, int ind) {
  indent(os, ind);
  std::visit(
      [&](const auto& node) {
        using T = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<T, ast::IntLit>) {
          os << "Int " << node.v << "\n";
        } else if constexpr (std::is_same_v<T, ast::FloatLit>) {
          os << "Float " << node.v << "\n";
        } else if constexpr (std::is_same_v<T, ast::CharLit>) {
          os << "Char '" << (node.v == '\n' ? "\\n" : node.v == '\0' ? "\\0" : std::string(1, node.v)) << "'\n";
        } else if constexpr (std::is_same_v<T, ast::StrLit>) {
          os << "String \"" << node.v << "\"\n";
        } else if constexpr (std::is_same_v<T, ast::BoolLit>) {
          os << "Bool " << (node.v ? "true" : "false") << "\n";
        } else if constexpr (std::is_same_v<T, ast::Ident>) {
          os << "Ident " << node.name << "\n";
        } else if constexpr (std::is_same_v<T, ast::EmptyComb>) {
          os << "EmptyComb {}\n";
        } else if constexpr (std::is_same_v<T, ast::CombLit>) {
          os << "CombLit\n";
          for (const auto& b : node.items) {
            indent(os, ind + 1);
            os << (b.recursive ? "<- " : "= ") << b.key << "\n";
            dumpExpr(*b.value, os, ind + 2);
          }
        } else if constexpr (std::is_same_v<T, ast::CombSetLit>) {
          os << "CombSetLit\n";
          for (const auto& [k, cat] : node.items) {
            indent(os, ind + 1);
            os << ": " << k << "\n";
            dumpExpr(*cat, os, ind + 2);
          }
        } else if constexpr (std::is_same_v<T, ast::EnumSetLit>) {
          os << "EnumSetLit\n";
          for (const auto& item : node.items) dumpExpr(*item, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::CondSetLit>) {
          os << "CondSetLit {...|\n";
          dumpExpr(*node.pred, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::ArrayLit>) {
          os << "ArrayLit\n";
          for (const auto& item : node.items) dumpExpr(*item, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::StructLit>) {
          os << "StructLit ()\n";
          for (const auto& item : node.items) dumpExpr(*item, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::Unary>) {
          os << "Unary " << tokenKindName(node.op) << "\n";
          dumpExpr(*node.operand, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::Binary>) {
          os << "Binary " << tokenKindName(node.op) << "\n";
          dumpExpr(*node.lhs, os, ind + 1);
          dumpExpr(*node.rhs, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::Lambda>) {
          os << "Lambda\n";
          indent(os, ind + 1);
          os << "params\n";
          for (const auto& p : node.params) dumpParam(p, os, ind + 2);
          if (node.retCat) {
            indent(os, ind + 1);
            os << "->\n";
            dumpExpr(*node.retCat, os, ind + 2);
          }
          indent(os, ind + 1);
          os << "body\n";
          dumpExpr(*node.body, os, ind + 2);
        } else if constexpr (std::is_same_v<T, ast::Generic>) {
          os << "Generic <>\n";
          for (const auto& [name, bound] : node.params) {
            indent(os, ind + 1);
            os << name << "\n";
            if (bound) dumpExpr(*bound, os, ind + 2);
          }
          dumpExpr(*node.body, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::Call>) {
          os << "Call\n";
          dumpExpr(*node.func, os, ind + 1);
          for (const auto& arg : node.args) dumpExpr(*arg, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::Project>) {
          os << "Project ." << node.key << "\n";
          dumpExpr(*node.obj, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::Index>) {
          os << "Index []\n";
          dumpExpr(*node.obj, os, ind + 1);
          dumpExpr(*node.index, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::If>) {
          os << "If\n";
          dumpExpr(*node.cond, os, ind + 1);
          dumpExpr(*node.then, os, ind + 1);
          if (node.els) dumpExpr(*node.els, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::Let>) {
          os << "Let\n";
          dumpExpr(*node.comb, os, ind + 1);
          dumpExpr(*node.body, os, ind + 1);
        } else if constexpr (std::is_same_v<T, ast::Sugar>) {
          os << "Sugar ``\n";
          dumpExpr(*node.inner, os, ind + 1);
        }
      },
      e.node);
}

void dumpParam(const ast::Param& p, std::ostream& os, int ind) {
  indent(os, ind);
  if (p.pack == ast::Pack::Rest) os << "...";
  if (p.pack == ast::Pack::All) os << "....";
  if (!p.name.empty()) {
    os << p.name << "\n";
  } else if (p.extractAll) {
    os << "{...}\n";
  } else {
    os << "{";
    for (std::size_t i = 0; i < p.keys.size(); ++i)
      os << (i ? ", " : "") << p.keys[i];
    os << "}\n";
  }
  if (p.category) dumpExpr(*p.category, os, ind + 1);
}

} // namespace

namespace {

void printCat(const CatPtr& c, std::ostream& os) {
  std::visit(
      [&](const auto& node) {
        using T = std::decay_t<decltype(node)>;
        if constexpr (std::is_same_v<T, CatV::Builtin>) {
          os << node.name;
        } else if constexpr (std::is_same_v<T, CatV::Enum>) {
          os << "{ ";
          for (std::size_t i = 0; i < node.values.size(); ++i) {
            if (i) os << ", ";
            printValue(node.values[i], os);
          }
          os << " }";
        } else if constexpr (std::is_same_v<T, CatV::Comb>) {
          os << "{ ";
          for (std::size_t i = 0; i < node.fields.size(); ++i) {
            if (i) os << ", ";
            os << node.fields[i].first << ": ";
            printCat(node.fields[i].second, os);
          }
          os << " }";
        } else if constexpr (std::is_same_v<T, CatV::Union>) {
          os << "(";
          printCat(node.a, os);
          os << " | ";
          printCat(node.b, os);
          os << ")";
        } else if constexpr (std::is_same_v<T, CatV::Inter>) {
          os << "(";
          printCat(node.a, os);
          os << " & ";
          printCat(node.b, os);
          os << ")";
        } else if constexpr (std::is_same_v<T, CatV::Func>) {
          os << "(";
          for (std::size_t i = 0; i < node.params.size(); ++i) {
            if (i) os << ", ";
            printCat(node.params[i], os);
          }
          os << ") -> ";
          printCat(node.ret, os);
        }
      },
      c->v);
}

} // namespace

void printValue(const V& v, std::ostream& os) {
  std::visit(
      [&](const auto& x) {
        using T = std::decay_t<decltype(x)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          os << "{}";
        } else if constexpr (std::is_same_v<T, long long>) {
          os << x;
        } else if constexpr (std::is_same_v<T, double>) {
          os << x;
        } else if constexpr (std::is_same_v<T, char>) {
          if (x == '\n') os << "'\\n'";
          else if (x == '\0') os << "'\\0'";
          else os << "'" << x << "'";
        } else if constexpr (std::is_same_v<T, std::string>) {
          os << "\"" << x << "\"";
        } else if constexpr (std::is_same_v<T, bool>) {
          os << (x ? "true" : "false");
        } else if constexpr (std::is_same_v<T, CombV>) {
          if (x.items.empty()) {
            os << "{}";
            return;
          }
          os << "{ ";
          for (std::size_t i = 0; i < x.items.size(); ++i) {
            if (i) os << ", ";
            os << x.items[i].first << " = ";
            printValue(x.items[i].second, os);
          }
          os << " }";
        } else if constexpr (std::is_same_v<T, ArrayV>) {
          os << "[";
          for (std::size_t i = 0; i < x.items.size(); ++i) {
            if (i) os << ", ";
            printValue(x.items[i], os);
          }
          os << "]";
        } else if constexpr (std::is_same_v<T, FuncV>) {
          os << (x.isNative ? "<native>" : "<function>");
        } else if constexpr (std::is_same_v<T, IrRef>) {
          os << "<ssa " << x.name << ": " << irTyName(x.ty) << ">";
        } else if constexpr (std::is_same_v<T, CatPtr>) {
          printCat(x, os);
        }
      },
      v->v);
}

void dumpProgram(const ast::Program& prog, std::ostream& os) {
  for (const auto& d : prog.decls) {
    os << (d.isUnsafe ? "unsafe " : "");
    if (d.extractAll) {
      os << "{...}";
    } else if (!d.pattern.empty()) {
      os << "{";
      for (std::size_t i = 0; i < d.pattern.size(); ++i)
        os << (i ? ", " : "") << d.pattern[i];
      os << "}";
    } else {
      os << d.name;
    }
    os << (d.recursive ? " <-\n" : " =\n");
    dumpExpr(*d.value, os, 1);
  }
}

} // namespace ham
