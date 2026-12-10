#include "dump.hpp"
#include "eval.hpp"
#include "ir.hpp"
#include "lexer.hpp"
#include "parser.hpp"

#include <cstdlib>
#include <fstream>
#include <pthread.h>
#include <iostream>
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

// 顶层 import 声明展开（include 语义，0x02）：DFS 前序拼接，按拼接路径
// 字符串记忆化去重；相对路径相对引入文件所在目录解析
std::string dirName(const std::string& p) {
  auto pos = p.find_last_of('/');
  return pos == std::string::npos ? "" : p.substr(0, pos);
}

std::string joinPath(const std::string& dir, const std::string& p) {
  if (dir.empty() || p.front() == '/') return p;
  return dir + "/" + p;
}

ham::ast::Program expandProgram(ham::ast::Program prog, const std::string& dir,
                                std::set<std::string>& seen) {
  ham::ast::Program out;
  for (auto& d : prog.decls) {
    if (!d.isImport) {
      out.decls.push_back(std::move(d));
      continue;
    }
    if (d.name.size() < 4 || d.name.compare(d.name.size() - 4, 4, ".ham") != 0)
      throw ham::CompileError(
          "顶层 import 声明须为 .ham 文件路径: " + d.name +
          "（神谕模块用绑定形式 { os } = import(\"os\")）");
    std::string full = joinPath(dir, d.name);
    if (seen.count(full)) continue;
    seen.insert(full);
    ham::Lexer lex(readFile(full));
    auto sub = ham::Parser(lex.tokenize()).parseProgram();
    sub = expandProgram(std::move(sub), dirName(full), seen);
    for (auto& sd : sub.decls) out.decls.push_back(std::move(sd));
  }
  return out;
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
      std::set<std::string> seen;
      prog = expandProgram(std::move(prog), dirName(path), seen);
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
      std::set<std::string> seen;
      prog = expandProgram(std::move(prog), dirName(path), seen);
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
