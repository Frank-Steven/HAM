#pragma once

#include "ast.hpp"

#include <iosfwd>

namespace ham {

// 以树形文本形式输出 AST，用于调试与测试
void dumpProgram(const ast::Program& prog, std::ostream& os);

} // namespace ham
