#include "dump.hpp"
#include "eval.hpp"
#include "ir.hpp"
#include "lexer.hpp"
#include "parser.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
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

void printUsage(const char* argv0) {
  std::cerr << "usage: " << argv0 << " <file.ham> [--tokens | --ast | --eval]\n"
            << "       " << argv0
            << " <file.ham> [--entry=<name>] [--emit=<out.ll | ->] [--exe=<out>]\n";
}

} // namespace

int main(int argc, char** argv) {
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
