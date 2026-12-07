#include "dump.hpp"
#include "lexer.hpp"
#include "parser.hpp"

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

std::string readFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw ham::CompileError("cannot open file: " + path);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void printUsage(const char* argv0) {
  std::cerr << "usage: " << argv0 << " <file.ham> [--tokens | --ast]\n";
}

} // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    printUsage(argv[0]);
    return 1;
  }

  std::string path = argv[1];
  std::string mode = argc >= 3 ? argv[2] : "--ast";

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

    std::cerr << "unknown mode: " << mode << "\n";
    printUsage(argv[0]);
    return 1;
  } catch (const ham::CompileError& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
  }
}
