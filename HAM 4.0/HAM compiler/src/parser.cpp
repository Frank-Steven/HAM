#include "parser.hpp"

#include "lexer.hpp"

namespace ham {

namespace {

// 中缀运算符优先级；0 表示不是中缀运算符
int infixPrec(TokenKind kind) {
  switch (kind) {
  case TokenKind::KwIs:
  case TokenKind::KwIsnt:
  case TokenKind::KwSubseteq:
  case TokenKind::KwSubset:
  case TokenKind::KwAs:
    return 2;
  case TokenKind::KwWhere:
    return 3;
  case TokenKind::Pipe:
  case TokenKind::Delta:
  case TokenKind::Extend:
    return 4;
  case TokenKind::FatArrow:
    return 5;
  case TokenKind::Arrow:
    return 6;
  case TokenKind::OrOr:
    return 7;
  case TokenKind::AndAnd:
    return 8;
  case TokenKind::Bar:
  case TokenKind::Amp:
    return 9;
  case TokenKind::Eq:
  case TokenKind::Ne:
  case TokenKind::Lt:
  case TokenKind::Gt:
  case TokenKind::Le:
  case TokenKind::Ge:
  case TokenKind::Spaceship:
    return 10;
  case TokenKind::Plus:
  case TokenKind::Minus:
    return 11;
  case TokenKind::Star:
  case TokenKind::Slash:
  case TokenKind::Percent:
    return 12;
  default:
    return 0;
  }
}

bool isRightAssoc(TokenKind kind) {
  return kind == TokenKind::FatArrow || kind == TokenKind::Arrow;
}

} // namespace

const Token& Parser::peek(std::size_t off) const {
  std::size_t i = pos_ + off;
  if (i >= toks_.size()) return toks_.back();
  return toks_[i];
}

bool Parser::at(TokenKind kind) const { return peek().kind == kind; }

bool Parser::eof() const { return at(TokenKind::EndOfFile); }

const Token& Parser::take() { return toks_[pos_++]; }

bool Parser::eat(TokenKind kind) {
  if (at(kind)) {
    take();
    return true;
  }
  return false;
}

const Token& Parser::expect(TokenKind kind, const char* what) {
  if (!at(kind)) {
    fail(std::string("expected ") + what + ", found '" + peek().text + "' (" +
         tokenKindName(peek().kind) + ")");
  }
  return take();
}

void Parser::skipNewlines() {
  while (at(TokenKind::Newline)) take();
}

void Parser::fail(const std::string& msg) const {
  throw CompileError("parser: line " + std::to_string(peek().line) + ", col " +
                     std::to_string(peek().col) + ": " + msg);
}

ast::Program Parser::parseProgram() {
  ast::Program prog;
  skipNewlines();
  while (!eof()) {
    prog.decls.push_back(parseDecl());
    consumeDeclSep();
  }
  return prog;
}

bool Parser::atDeclSepOrEnd() const {
  return at(TokenKind::Comma) || at(TokenKind::Newline) ||
         at(TokenKind::EndOfFile) || at(TokenKind::RBrace);
}

void Parser::consumeDeclSep() {
  if (eat(TokenKind::Comma)) {
    skipNewlines();
    return;
  }
  if (at(TokenKind::Newline)) {
    skipNewlines();
    return;
  }
  if (at(TokenKind::EndOfFile) || at(TokenKind::RBrace)) return;
  fail("expected ',' or newline between declarations, found '" + peek().text + "'");
}

ast::Decl Parser::parseDecl() {
  ast::Decl decl;
  decl.isUnsafe = eat(TokenKind::KwUnsafe);
  decl.line = peek().line;
  decl.col = peek().col;

  if (at(TokenKind::Ident) && peek().text == "import" &&
      peek(1).kind == TokenKind::LParen && peek(2).kind == TokenKind::String &&
      peek(3).kind == TokenKind::RParen) {
    // 裸 import 声明已移除（0x00：文件即组合，顶层不允许自由表达式）
    fail("裸 import 声明已移除：文件导入须写作 {...} = import (\"" +
         std::string(peek(2).text) + "\")");
  }

  if (at(TokenKind::LBrace)) {
    // 提取声明：{x, y} = comb / 全提取 {...} = comb
    take();
    if (eat(TokenKind::Ellipsis3)) {
      decl.extractAll = true;
      expect(TokenKind::RBrace, "全提取模式 {...} 的 '}'");
    } else {
      while (!at(TokenKind::RBrace)) {
        decl.pattern.push_back(expect(TokenKind::Ident, "key name in pattern").text);
        if (!eat(TokenKind::Comma)) break;
        skipNewlines();
      }
      expect(TokenKind::RBrace, "'}'");
    }
    expect(TokenKind::Assign, "'='");
    decl.value = parseDeclValue();
    return decl;
  }

  decl.name = expect(TokenKind::Ident, "key name").text;
  if (eat(TokenKind::RecBind)) {
    decl.recursive = true;
  } else {
    expect(TokenKind::Assign, "'=' or '<-'");
  }
  decl.value = parseDeclValue();
  return decl;
}

ast::P Parser::parseDeclValue() {
  skipNewlines();
  // 泛型标记：<T: U> body；声明值不允许以 < 开头，因此无歧义
  if (at(TokenKind::Lt)) {
    auto& lt = take();
    struct GtGuard {
      bool& ref;
      bool saved;
      ~GtGuard() { ref = saved; }
    } guard{stopGt_, stopGt_};
    stopGt_ = true;
    std::vector<std::pair<std::string, ast::P>> params;
    do {
      skipNewlines();
      std::string name = expect(TokenKind::Ident, "generic parameter").text;
      ast::P bound;
      if (eat(TokenKind::Colon)) bound = parseExpr(6);
      params.emplace_back(std::move(name), std::move(bound));
      skipNewlines();
    } while (eat(TokenKind::Comma));
    stopGt_ = guard.saved;
    expect(TokenKind::Gt, "'>'");
    auto body = parseExpr(2);
    return ast::make(ast::Generic{std::move(params), std::move(body)}, lt.line, lt.col);
  }
  return parseExpr(2);
}

ast::P Parser::parseExpr(int minPrec) {
  auto lhs = parsePrefix();

  while (true) {
    // 换行后不紧跟运算符时，表达式在行尾结束；恢复换行位置
    std::size_t save = pos_;
    skipNewlines();
    TokenKind kind = peek().kind;
    if (stopGt_ && kind == TokenKind::Gt) {
      pos_ = save;
      break;
    }
    int prec = infixPrec(kind);
    if (prec == 0 || prec < minPrec) {
      pos_ = save;
      break;
    }
    auto& op = take();

    if (kind == TokenKind::FatArrow) {
      // 单参函数糖：lhs 必须是单个标识符
      auto* id = std::get_if<ast::Ident>(&lhs->node);
      if (!id) fail("left of '=>' must be a parameter list or a single identifier");
      ast::Param p;
      p.name = id->name;
      std::vector<ast::Param> params;
      params.push_back(std::move(p));
      auto body = parseExpr(5); // 右结合：允许 x => y => ...
      lhs = ast::make(ast::Lambda{std::move(params), nullptr, std::move(body)},
                      op.line, op.col);
      continue;
    }

    auto rhs = parseExpr(isRightAssoc(kind) ? prec : prec + 1);
    lhs = ast::make(ast::Binary{kind, std::move(lhs), std::move(rhs)}, op.line, op.col);
  }
  return lhs;
}

ast::P Parser::parsePrefix() {
  skipNewlines();
  const Token& t = peek();
  switch (t.kind) {
  case TokenKind::Int: {
    take();
    return ast::make(ast::IntLit{std::stoll(t.text)}, t.line, t.col);
  }
  case TokenKind::Float: {
    take();
    return ast::make(ast::FloatLit{std::stod(t.text)}, t.line, t.col);
  }
  case TokenKind::Char: {
    take();
    return parsePostfix(
        ast::make(ast::CharLit{t.text.empty() ? '\0' : t.text[0]}, t.line, t.col));
  }
  case TokenKind::String: {
    take();
    return parsePostfix(ast::make(ast::StrLit{t.text}, t.line, t.col));
  }
  case TokenKind::True:
  case TokenKind::False: {
    take();
    return ast::make(ast::BoolLit{t.kind == TokenKind::True}, t.line, t.col);
  }
  case TokenKind::Ident: {
    take();
    return parsePostfix(ast::make(ast::Ident{t.text}, t.line, t.col));
  }
  case TokenKind::Underscore: {
    take();
    return parsePostfix(ast::make(ast::Ident{"_"}, t.line, t.col));
  }
  case TokenKind::Bang:
  case TokenKind::Tilde:
  case TokenKind::Minus: {
    take();
    auto operand = parseExpr(13);
    return ast::make(ast::Unary{t.kind, std::move(operand)}, t.line, t.col);
  }
  case TokenKind::LParen:
    return parseParen();
  case TokenKind::LBrace:
    return parsePostfix(parseBrace());
  case TokenKind::LBracket:
    return parsePostfix(parseArray());
  case TokenKind::KwIf:
    return parseIf();
  case TokenKind::KwLet:
    return parseLet();
  case TokenKind::Backtick: {
    // 反引号糖在解析期脱糖：`e` ≡ (_) => e
    take();
    auto inner = parseExpr(2);
    expect(TokenKind::Backtick, "closing '`'");
    std::vector<ast::Param> params;
    ast::Param p;
    p.name = "_";
    params.push_back(std::move(p));
    return ast::make(ast::Lambda{std::move(params), nullptr, std::move(inner)},
                     t.line, t.col);
  }
  default:
    fail(std::string("unexpected token '") + t.text + "' (" + tokenKindName(t.kind) + ")");
  }
}

ast::P Parser::parsePostfix(ast::P base) {
  while (true) {
    std::size_t save = pos_;
    skipNewlines();
    const Token& t = peek();
    if (t.kind == TokenKind::Dot) {
      take();
      std::string key = expect(TokenKind::Ident, "key after '.'").text;
      base = ast::make(ast::Project{std::move(base), std::move(key)}, t.line, t.col);
      continue;
    }
    if (t.kind == TokenKind::LBracket) {
      take();
      auto idx = parseExpr(2);
      expect(TokenKind::RBracket, "']'");
      base = ast::make(ast::Index{std::move(base), std::move(idx)}, t.line, t.col);
      continue;
    }
    if (t.kind == TokenKind::Dollar) {
      take();
      expect(TokenKind::LParen, "'(' after '$'");
      std::vector<ast::P> args;
      skipNewlines();
      if (!at(TokenKind::RParen)) {
        do {
          skipNewlines();
          args.push_back(parseExpr(2));
          skipNewlines();
        } while (eat(TokenKind::Comma));
      }
      expect(TokenKind::RParen, "')'");
      base = ast::make(ast::Call{std::move(base), std::move(args)}, t.line, t.col);
      continue;
    }
    if (t.kind == TokenKind::LParen) {
      // 省略 $ 的直接调用
      take();
      std::vector<ast::P> args;
      skipNewlines();
      if (!at(TokenKind::RParen)) {
        do {
          skipNewlines();
          args.push_back(parseExpr(2));
          skipNewlines();
        } while (eat(TokenKind::Comma));
      }
      expect(TokenKind::RParen, "')'");
      base = ast::make(ast::Call{std::move(base), std::move(args)}, t.line, t.col);
      continue;
    }
    pos_ = save;
    break;
  }
  return base;
}

ast::P Parser::parseParen() {
  const Token& lparen = expect(TokenKind::LParen, "'('");

  // 回溯判定：参数列表 + (-> 范畴)? + => 则为函数
  std::size_t save = pos_;
  std::vector<ast::Param> params;
  if (tryParseParams(params)) {
    skipNewlines();
    ast::P retCat;
    if (eat(TokenKind::Arrow)) retCat = parseExpr(6);
    skipNewlines();
    if (at(TokenKind::FatArrow)) {
      take();
      auto body = parseExpr(5);
      return ast::make(
          ast::Lambda{std::move(params), std::move(retCat), std::move(body)},
          lparen.line, lparen.col);
    }
  }
  pos_ = save;

  // 结构 / 括号表达式
  skipNewlines();
  if (at(TokenKind::RParen)) {
    take();
    return ast::make(ast::StructLit{}, lparen.line, lparen.col);
  }
  std::vector<ast::P> items;
  do {
    skipNewlines();
    items.push_back(parseExpr(2));
    skipNewlines();
  } while (eat(TokenKind::Comma));
  expect(TokenKind::RParen, "')'");

  if (items.size() == 1) return parsePostfix(std::move(items.front()));
  return parsePostfix(
      ast::make(ast::StructLit{std::move(items)}, lparen.line, lparen.col));
}

bool Parser::tryParseParams(std::vector<ast::Param>& out) {
  skipNewlines();
  if (at(TokenKind::RParen)) {
    take(); // 空参数列表 ()
    return true;
  }
  std::vector<ast::Param> params;
  while (true) {
    try {
      params.push_back(parseParam());
    } catch (const CompileError&) {
      return false;
    }
    skipNewlines();
    if (!eat(TokenKind::Comma)) break;
    skipNewlines();
  }
  if (!at(TokenKind::RParen)) return false;
  take();
  out = std::move(params);
  return true;
}

ast::Param Parser::parseParam() {
  skipNewlines();
  ast::Param p;
  if (eat(TokenKind::Ellipsis4)) {
    p.pack = ast::Pack::All;
  } else if (eat(TokenKind::Ellipsis3)) {
    p.pack = ast::Pack::Rest;
  }
  if (at(TokenKind::LBrace)) {
    // 组合解构参数 ({x, y}) / 全提取 ({...})
    take();
    if (eat(TokenKind::Ellipsis3)) {
      p.extractAll = true;
      expect(TokenKind::RBrace, "全提取模式 {...} 的 '}'");
    } else {
      while (!at(TokenKind::RBrace)) {
        p.keys.push_back(expect(TokenKind::Ident, "key name in pattern").text);
        if (!eat(TokenKind::Comma)) break;
        skipNewlines();
      }
      expect(TokenKind::RBrace, "'}'");
    }
  } else if (at(TokenKind::Ident)) {
    p.name = take().text;
  } else if (at(TokenKind::Underscore)) {
    p.name = take().text;
  } else {
    fail("expected parameter name");
  }
  if (eat(TokenKind::Colon)) p.category = parseExpr(6);
  return p;
}

ast::P Parser::parseBrace() {
  const Token& lbrace = expect(TokenKind::LBrace, "'{'");
  skipNewlines();

  // 空组合 {}
  if (at(TokenKind::RBrace)) {
    take();
    return ast::make(ast::EmptyComb{}, lbrace.line, lbrace.col);
  }

  // 条件范畴 {...| f}
  if (at(TokenKind::Ellipsis3)) {
    take();
    expect(TokenKind::Bar, "'|' after '...'");
    auto pred = parseExpr(2);
    skipNewlines();
    expect(TokenKind::RBrace, "'}'");
    return ast::make(ast::CondSetLit{std::move(pred)}, lbrace.line, lbrace.col);
  }

  // 判定组合字面量 { x = 1 } / 组合范畴 { x: Int } / 列举范畴 { 0, 1, 2 }
  if (at(TokenKind::Ident)) {
    TokenKind next = peek(1).kind;
    if (next == TokenKind::Assign || next == TokenKind::RecBind) {
      std::vector<ast::Bind> items;
      while (true) {
        skipNewlines();
        ast::Bind b;
        b.key = expect(TokenKind::Ident, "key name").text;
        if (eat(TokenKind::RecBind)) {
          b.recursive = true;
        } else {
          expect(TokenKind::Assign, "'=' or '<-'");
        }
        b.value = parseExpr(2);
        items.push_back(std::move(b));
        if (eat(TokenKind::Comma)) continue;
        if (at(TokenKind::Newline)) {
          skipNewlines();
          if (!at(TokenKind::RBrace)) continue;
        }
        break;
      }
      expect(TokenKind::RBrace, "'}'");
      return ast::make(ast::CombLit{std::move(items)}, lbrace.line, lbrace.col);
    }
    if (next == TokenKind::Colon) {
      std::vector<std::pair<std::string, ast::P>> items;
      while (true) {
        skipNewlines();
        std::string key = expect(TokenKind::Ident, "key name").text;
        expect(TokenKind::Colon, "':'");
        auto cat = parseExpr(6);
        items.emplace_back(std::move(key), std::move(cat));
        if (eat(TokenKind::Comma)) continue;
        if (at(TokenKind::Newline)) {
          skipNewlines();
          if (!at(TokenKind::RBrace)) continue;
        }
        break;
      }
      expect(TokenKind::RBrace, "'}'");
      return ast::make(ast::CombSetLit{std::move(items)}, lbrace.line, lbrace.col);
    }
  }

  // 列举范畴
  std::vector<ast::P> items;
  do {
    skipNewlines();
    items.push_back(parseExpr(2));
    skipNewlines();
  } while (eat(TokenKind::Comma));
  expect(TokenKind::RBrace, "'}'");
  return ast::make(ast::EnumSetLit{std::move(items)}, lbrace.line, lbrace.col);
}

ast::P Parser::parseArray() {
  const Token& lbracket = expect(TokenKind::LBracket, "'['");
  std::vector<ast::P> items;
  skipNewlines();
  if (!at(TokenKind::RBracket)) {
    do {
      skipNewlines();
      items.push_back(parseExpr(2));
      skipNewlines();
    } while (eat(TokenKind::Comma));
  }
  expect(TokenKind::RBracket, "']'");
  return ast::make(ast::ArrayLit{std::move(items)}, lbracket.line, lbracket.col);
}

ast::P Parser::parseIf() {
  const Token& kw = expect(TokenKind::KwIf, "'if'");
  expect(TokenKind::LParen, "'('");
  auto cond = parseExpr(2);
  expect(TokenKind::RParen, "')'");
  // then 分支延伸到 else 为止
  auto then = parseExpr(2);
  ast::P els;
  std::size_t save = pos_;
  skipNewlines();
  if (at(TokenKind::KwElse)) {
    take();
    // else 分支只吸收 || 及更紧的算符；否则作用于整个 if
    els = parseExpr(7);
  } else {
    pos_ = save;
  }
  return ast::make(ast::If{std::move(cond), std::move(then), std::move(els)},
                   kw.line, kw.col);
}

ast::P Parser::parseLet() {
  const Token& kw = expect(TokenKind::KwLet, "'let'");
  auto comb = parseExpr(2);
  skipNewlines();
  expect(TokenKind::KwIn, "'in'");
  auto body = parseExpr(2);
  return ast::make(ast::Let{std::move(comb), std::move(body)}, kw.line, kw.col);
}

} // namespace ham
