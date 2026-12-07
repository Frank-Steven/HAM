#include "lexer.hpp"

#include <array>
#include <cctype>
#include <unordered_map>

namespace ham {

const char* tokenKindName(TokenKind kind) {
  switch (kind) {
  case TokenKind::Int: return "Int";
  case TokenKind::Float: return "Float";
  case TokenKind::Char: return "Char";
  case TokenKind::String: return "String";
  case TokenKind::True: return "true";
  case TokenKind::False: return "false";
  case TokenKind::Ident: return "Ident";
  case TokenKind::Underscore: return "_";
  case TokenKind::KwIf: return "if";
  case TokenKind::KwElse: return "else";
  case TokenKind::KwLet: return "let";
  case TokenKind::KwIn: return "in";
  case TokenKind::KwWhere: return "where";
  case TokenKind::KwIs: return "is";
  case TokenKind::KwIsnt: return "isnt";
  case TokenKind::KwAs: return "as";
  case TokenKind::KwSubseteq: return "subseteq";
  case TokenKind::KwSubset: return "subset";
  case TokenKind::KwUnsafe: return "unsafe";
  case TokenKind::LParen: return "(";
  case TokenKind::RParen: return ")";
  case TokenKind::LBrace: return "{";
  case TokenKind::RBrace: return "}";
  case TokenKind::LBracket: return "[";
  case TokenKind::RBracket: return "]";
  case TokenKind::Comma: return ",";
  case TokenKind::Colon: return ":";
  case TokenKind::Dot: return ".";
  case TokenKind::Dollar: return "$";
  case TokenKind::Backtick: return "`";
  case TokenKind::Ellipsis3: return "...";
  case TokenKind::Ellipsis4: return "....";
  case TokenKind::Assign: return "=";
  case TokenKind::RecBind: return "<-";
  case TokenKind::Arrow: return "->";
  case TokenKind::FatArrow: return "=>";
  case TokenKind::Delta: return "<|";
  case TokenKind::Pipe: return "|>";
  case TokenKind::Extend: return "<~";
  case TokenKind::Plus: return "+";
  case TokenKind::Minus: return "-";
  case TokenKind::Star: return "*";
  case TokenKind::Slash: return "/";
  case TokenKind::Percent: return "%";
  case TokenKind::Eq: return "==";
  case TokenKind::Ne: return "!=";
  case TokenKind::Lt: return "<";
  case TokenKind::Gt: return ">";
  case TokenKind::Le: return "<=";
  case TokenKind::Ge: return ">=";
  case TokenKind::Spaceship: return "<=>";
  case TokenKind::AndAnd: return "&&";
  case TokenKind::OrOr: return "||";
  case TokenKind::Bang: return "!";
  case TokenKind::Tilde: return "~";
  case TokenKind::Amp: return "&";
  case TokenKind::Bar: return "|";
  case TokenKind::Newline: return "<newline>";
  case TokenKind::EndOfFile: return "<eof>";
  }
  return "<unknown>";
}

namespace {

const std::unordered_map<std::string, TokenKind> kKeywords = {
    {"if", TokenKind::KwIf},         {"else", TokenKind::KwElse},
    {"let", TokenKind::KwLet},       {"in", TokenKind::KwIn},
    {"where", TokenKind::KwWhere},   {"is", TokenKind::KwIs},
    {"isnt", TokenKind::KwIsnt},     {"as", TokenKind::KwAs},
    {"subseteq", TokenKind::KwSubseteq}, {"subset", TokenKind::KwSubset},
    {"unsafe", TokenKind::KwUnsafe}, {"true", TokenKind::True},
    {"false", TokenKind::False},
};

bool isIdentStart(char c) {
  return std::isalpha(static_cast<unsigned char>(c)) || c == '#';
}

bool isIdentCont(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '#';
}

// 按长度从长到短匹配
constexpr std::array kOps = {
    std::pair{"....", TokenKind::Ellipsis4},
    std::pair{"<=>", TokenKind::Spaceship},
    std::pair{"...", TokenKind::Ellipsis3},
    std::pair{"<-", TokenKind::RecBind},
    std::pair{"->", TokenKind::Arrow},
    std::pair{"=>", TokenKind::FatArrow},
    std::pair{"<|", TokenKind::Delta},
    std::pair{"|>", TokenKind::Pipe},
    std::pair{"<~", TokenKind::Extend},
    std::pair{"==", TokenKind::Eq},
    std::pair{"!=", TokenKind::Ne},
    std::pair{"<=", TokenKind::Le},
    std::pair{">=", TokenKind::Ge},
    std::pair{"&&", TokenKind::AndAnd},
    std::pair{"||", TokenKind::OrOr},
    std::pair{"+", TokenKind::Plus},
    std::pair{"-", TokenKind::Minus},
    std::pair{"*", TokenKind::Star},
    std::pair{"/", TokenKind::Slash},
    std::pair{"%", TokenKind::Percent},
    std::pair{"<", TokenKind::Lt},
    std::pair{">", TokenKind::Gt},
    std::pair{"=", TokenKind::Assign},
    std::pair{"!", TokenKind::Bang},
    std::pair{"~", TokenKind::Tilde},
    std::pair{"&", TokenKind::Amp},
    std::pair{"|", TokenKind::Bar},
    std::pair{"$", TokenKind::Dollar},
    std::pair{":", TokenKind::Colon},
    std::pair{",", TokenKind::Comma},
    std::pair{".", TokenKind::Dot},
    std::pair{"(", TokenKind::LParen},
    std::pair{")", TokenKind::RParen},
    std::pair{"[", TokenKind::LBracket},
    std::pair{"]", TokenKind::RBracket},
    std::pair{"{", TokenKind::LBrace},
    std::pair{"}", TokenKind::RBrace},
    std::pair{"`", TokenKind::Backtick},
    std::pair{"_", TokenKind::Underscore},
};

} // namespace

char Lexer::peek(std::size_t off) const {
  if (pos_ + off >= src_.size()) return '\0';
  return src_[pos_ + off];
}

char Lexer::take() {
  char c = src_[pos_++];
  if (c == '\n') {
    ++line_;
    col_ = 1;
  } else {
    ++col_;
  }
  return c;
}

bool Lexer::startsWith(const char* s) const {
  for (std::size_t i = 0; s[i] != '\0'; ++i) {
    if (peek(i) != s[i]) return false;
  }
  return true;
}

Token Lexer::make(TokenKind kind, std::string text, std::size_t line, std::size_t col) const {
  return Token{kind, std::move(text), line, col};
}

[[noreturn]] static void failAt(std::size_t line, std::size_t col, const std::string& msg) {
  throw CompileError("lexer: line " + std::to_string(line) + ", col " +
                     std::to_string(col) + ": " + msg);
}

std::vector<Token> Lexer::tokenize() {
  std::vector<Token> out;
  while (pos_ < src_.size()) {
    char c = peek();

    // 空白（不含换行）
    if (c == ' ' || c == '\t' || c == '\r') {
      take();
      continue;
    }

    // 换行是结构符号（省略 , 时分隔键值对）
    if (c == '\n') {
      std::size_t line = line_, col = col_;
      take();
      out.push_back(make(TokenKind::Newline, "\n", line, col));
      continue;
    }

    // 注释
    if (startsWith("//")) {
      while (pos_ < src_.size() && peek() != '\n') take();
      continue;
    }
    if (startsWith("/*")) {
      std::size_t line = line_, col = col_;
      take();
      take();
      while (pos_ < src_.size() && !startsWith("*/")) take();
      if (pos_ >= src_.size()) failAt(line, col, "unterminated block comment");
      take();
      take();
      continue;
    }

    // 数字
    if (std::isdigit(static_cast<unsigned char>(c))) {
      out.push_back(lexNumber());
      continue;
    }

    // 标识符 / 关键字
    if (isIdentStart(c) || (c == '_' && isIdentCont(peek(1)))) {
      out.push_back(lexIdentOrKeyword());
      continue;
    }

    // 字符 / 字符串字面量
    if (c == '\'') {
      out.push_back(lexChar());
      continue;
    }
    if (c == '"') {
      out.push_back(lexString());
      continue;
    }

    // 运算符与标点
    out.push_back(lexOperatorOrPunct());
  }
  out.push_back(make(TokenKind::EndOfFile, "", line_, col_));
  return out;
}

Token Lexer::lexNumber() {
  std::size_t line = line_, col = col_;
  std::string text;
  while (std::isdigit(static_cast<unsigned char>(peek()))) text += take();
  bool isFloat = false;
  if (peek() == '.' && std::isdigit(static_cast<unsigned char>(peek(1)))) {
    isFloat = true;
    text += take();
    while (std::isdigit(static_cast<unsigned char>(peek()))) text += take();
  }
  return make(isFloat ? TokenKind::Float : TokenKind::Int, std::move(text), line, col);
}

Token Lexer::lexIdentOrKeyword() {
  std::size_t line = line_, col = col_;
  std::string text;
  while (isIdentCont(peek())) text += take();
  auto it = kKeywords.find(text);
  if (it != kKeywords.end()) return make(it->second, std::move(text), line, col);
  return make(TokenKind::Ident, std::move(text), line, col);
}

Token Lexer::lexChar() {
  std::size_t line = line_, col = col_;
  take(); // '
  std::string text;
  if (peek() == '\\') {
    take();
    char e = take();
    switch (e) {
    case 'n': text = "\n"; break;
    case 't': text = "\t"; break;
    case 'r': text = "\r"; break;
    case '0': text = std::string(1, '\0'); break;
    case '\\': text = "\\"; break;
    case '\'': text = "'"; break;
    default: failAt(line, col, std::string("unknown escape '\\") + e + "'");
    }
  } else if (peek() != '\0' && peek() != '\n' && peek() != '\'') {
    text += take();
  } else {
    failAt(line, col, "empty or invalid char literal");
  }
  if (peek() != '\'') failAt(line, col, "unterminated char literal");
  take(); // '
  return make(TokenKind::Char, std::move(text), line, col);
}

Token Lexer::lexString() {
  std::size_t line = line_, col = col_;
  take(); // "
  std::string text;
  while (true) {
    char c = peek();
    if (c == '\0' || c == '\n') failAt(line, col, "unterminated string literal");
    if (c == '"') {
      take();
      break;
    }
    if (c == '\\') {
      take();
      char e = take();
      switch (e) {
      case 'n': text += '\n'; break;
      case 't': text += '\t'; break;
      case 'r': text += '\r'; break;
      case '0': text += '\0'; break;
      case '\\': text += '\\'; break;
      case '"': text += '"'; break;
      default: failAt(line, col, std::string("unknown escape '\\") + e + "'");
      }
      continue;
    }
    // TODO(seed): ${...} 字符串插值暂不支持，按普通字符读入
    text += take();
  }
  return make(TokenKind::String, std::move(text), line, col);
}

Token Lexer::lexOperatorOrPunct() {
  std::size_t line = line_, col = col_;
  for (auto [text, kind] : kOps) {
    if (startsWith(text)) {
      for (const char* p = text; *p != '\0'; ++p) take();
      return make(kind, text, line, col);
    }
  }
  failAt(line, col, std::string("unexpected character '") + peek() + "'");
}

} // namespace ham
