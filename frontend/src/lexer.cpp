#include "mulang_frontend/lexer.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace mulang_frontend {
namespace {

constexpr std::int64_t kMaxIntLiteral = 4611686018427387903LL;

bool is_digit(int c) { return c >= '0' && c <= '9'; }

bool is_letter(int c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

int digit_value(int c) {
  if (is_digit(c)) { return c - '0'; }
  if (c >= 'a' && c <= 'f') { return c - 'a' + 10; }
  if (c >= 'A' && c <= 'F') { return c - 'A' + 10; }
  return -1;
}

const std::unordered_map<std::string, Tok>& keywords() {
  static const std::unordered_map<std::string, Tok> table = {
      {"var", Tok::Var},       {"val", Tok::Val},
      {"def", Tok::Def},       {"extern", Tok::Extern},
      {"module", Tok::Module}, {"import", Tok::Import},
      {"export", Tok::Export}, {"from", Tok::From},
      {"as", Tok::As},         {"type", Tok::Type},
      {"data", Tok::Data},     {"enum", Tok::Enum},
      {"record", Tok::Record}, {"trait", Tok::Trait},
      {"implement", Tok::Implement},
      {"operator", Tok::Operator},
      {"for", Tok::For},       {"in", Tok::In},
      {"new", Tok::New},       {"return", Tok::Return},
      {"break", Tok::Break},   {"continue", Tok::Continue},
      {"match", Tok::Match},   {"case", Tok::Case},
      {"and", Tok::And},       {"or", Tok::Or},
      {"not", Tok::Not},       {"while", Tok::While},
      {"if", Tok::If},         {"else", Tok::Else},
      {"print", Tok::Print},   {"Int", Tok::TInt},
      {"Float", Tok::TFloat},  {"Double", Tok::TDouble},
      {"Bool", Tok::TBool},    {"String", Tok::TString},
      {"Unit", Tok::TUnit},    {"Array", Tok::Array},
      {"true", Tok::True},     {"false", Tok::False},
      {"unit", Tok::Unit},
  };
  return table;
}

Tok single_char_token(int c) {
  switch (c) {
    case '@':
      return Tok::At;
    case '(':
      return Tok::LParen;
    case ')':
      return Tok::RParen;
    case '{':
      return Tok::LBrace;
    case '}':
      return Tok::RBrace;
    case '[':
      return Tok::LBracket;
    case ']':
      return Tok::RBracket;
    case ';':
      return Tok::Semicolon;
    case ',':
      return Tok::Comma;
    case '.':
      return Tok::Dot;
    case ':':
      return Tok::Colon;
    case '=':
      return Tok::Assign;
    case '$':
      return Tok::Dollar;
    case '|':
      return Tok::Pipe;
    case '<':
      return Tok::Lt;
    case '>':
      return Tok::Gt;
    case '&':
      return Tok::Amp;
    case '^':
      return Tok::Caret;
    case '~':
      return Tok::Tilde;
    case '+':
      return Tok::Plus;
    case '-':
      return Tok::Minus;
    case '*':
      return Tok::Star;
    case '/':
      return Tok::Slash;
    case '%':
      return Tok::Percent;
    default:
      return Tok::Eof;
  }
}

class LexerImpl {
 public:
  explicit LexerImpl(std::string_view source) : source_(source) {}

  LexResult run() {
    LexResult result;
    while (true) {
      Token token = next();
      token.end_offset = offset_;
      token.end_line = line_;
      token.end_column = column_;
      const bool eof = token.kind == Tok::Eof;
      result.tokens.push_back(std::move(token));
      if (eof) { break; }
    }
    result.error = error_;
    return result;
  }

 private:
  int byte(int ahead) const {
    const std::size_t index = static_cast<std::size_t>(offset_ + ahead);
    if (index >= source_.size()) { return -1; }
    return static_cast<unsigned char>(source_[index]);
  }

  void take() {
    if (offset_ >= static_cast<int>(source_.size())) { return; }
    if (byte(0) == '\n') {
      line_ += 1;
      column_ = 1;
    } else {
      column_ += 1;
    }
    offset_ += 1;
  }

  void fail(const char* message) {
    if (error_.message.empty()) {
      error_.message = message;
      error_.line = line_;
      error_.column = column_;
    }
    offset_ = static_cast<int>(source_.size());
  }

  std::string slice(int start) const {
    if (start < 0 || start > static_cast<int>(source_.size())) {
      return std::string();
    }
    return std::string(source_.substr(static_cast<std::size_t>(start),
                                      static_cast<std::size_t>(offset_ - start)));
  }

  void skip() {
    bool scanning = true;
    while (scanning && error_.message.empty()) {
      const int c = byte(0);
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        take();
      } else if (c == '#') {
        while (byte(0) != -1 && byte(0) != '\n' && byte(0) != '\r') { take(); }
      } else if (c == '(' && byte(1) == '*') {
        take();
        take();
        while (byte(0) != -1 &&
               !(byte(0) == '*' && byte(1) == ')')) {
          take();
        }
        if (byte(0) == -1) {
          fail("Unclosed comment");
        } else {
          take();
          take();
        }
      } else {
        scanning = false;
      }
    }
  }

  Token next() {
    skip();
    const int start = offset_;
    const int line = line_;
    const int column = column_;
    const int c = byte(0);
    if (c == -1) { return Token{Tok::Eof, "", start, line, column}; }

    if (is_letter(c)) {
      take();
      while (is_letter(byte(0)) || is_digit(byte(0))) { take(); }
      std::string text = slice(start);
      const auto& table = keywords();
      const auto found = table.find(text);
      const Tok kind = found == table.end() ? Tok::Id : found->second;
      return Token{kind, std::move(text), start, line, column};
    }

    if (is_digit(c)) { return number(start, line, column); }

    if (c == '"') { return string_literal(start, line, column); }

    if (c == '.' && byte(1) == '.' && byte(2) == '.') {
      take();
      take();
      take();
      return Token{Tok::Ellipsis, "...", start, line, column};
    }

    if (c == '=' && byte(1) == '=') {
      take(); take();
      return Token{Tok::EqEq, "==", start, line, column};
    }
    if (c == '!' && byte(1) == '=') {
      take(); take();
      return Token{Tok::NotEq, "!=", start, line, column};
    }
    if (c == '<' && byte(1) == '=') {
      take(); take();
      return Token{Tok::Le, "<=", start, line, column};
    }
    if (c == '>' && byte(1) == '=') {
      take(); take();
      return Token{Tok::Ge, ">=", start, line, column};
    }
    if (c == '+' && byte(1) == '=') {
      take(); take();
      return Token{Tok::PlusAssign, "+=", start, line, column};
    }
    if (c == '=' && byte(1) == '>') {
      take(); take();
      return Token{Tok::FatArrow, "=>", start, line, column};
    }
    if (c == '-' && byte(1) == '>') {
      take(); take();
      return Token{Tok::Arrow, "->", start, line, column};
    }
    if (c == '|' && byte(1) == '>') {
      take(); take();
      return Token{Tok::PipeGreater, "|>", start, line, column};
    }
    if (c == '>' && byte(1) == '>') {
      take(); take();
      return Token{Tok::Shr, ">>", start, line, column};
    }
    if (c == '<' && byte(1) == '<') {
      take(); take();
      return Token{Tok::Shl, "<<", start, line, column};
    }

    const Tok one = single_char_token(c);
    if (one != Tok::Eof) {
      take();
      return Token{one, std::string(1, static_cast<char>(c)), start, line,
                   column};
    }

    fail("Unexpected character");
    return Token{Tok::Eof, "", start, line, column};
  }

  Token number(int start, int line, int column) {
    const int first = byte(0);
    int base = 10;
    bool prefixed = false;
    if (first == '0' &&
        (byte(1) == 'x' || byte(1) == 'X' || byte(1) == 'b' ||
         byte(1) == 'B')) {
      base = (byte(1) == 'b' || byte(1) == 'B') ? 2 : 16;
      prefixed = true;
      take();
      take();
    }

    std::int64_t integer = 0;
    bool overflow = false;
    int digits = 0;
    bool separated = false;
    bool last_separator = false;
    bool scanning = true;
    while (scanning && error_.message.empty()) {
      const int d = digit_value(byte(0));
      if (d >= 0 && d < base) {
        // Integer literals retain the established signed 63-bit range.
        if (integer > (kMaxIntLiteral - d) / base) {
          overflow = true;
        } else {
          integer = integer * base + d;
        }
        digits += 1;
        last_separator = false;
        take();
      } else if (byte(0) == '_') {
        if (digits == 0) {
          fail("Integer separator must follow a digit");
        } else {
          separated = true;
          last_separator = true;
          take();
        }
      } else {
        scanning = false;
      }
    }
    if (error_.message.empty() && (digits == 0 || last_separator)) {
      fail("Integer literal must end with a digit");
    }

    Tok kind = Tok::Int;
    if (!prefixed && byte(0) == '.' && is_digit(byte(1))) {
      kind = Tok::Double;
      take();
      while (is_digit(byte(0))) { take(); }
      // Consume an exponent only when it is complete (longest lexical match).
      if (byte(0) == 'e' || byte(0) == 'E') {
        int ahead = 1;
        if (byte(ahead) == '+' || byte(ahead) == '-') { ahead += 1; }
        if (is_digit(byte(ahead))) {
          take();
          if (byte(0) == '+' || byte(0) == '-') { take(); }
          while (is_digit(byte(0))) { take(); }
        }
      }
      if (byte(0) == 'f' || byte(0) == 'F') {
        kind = Tok::Float;
        take();
      } else if (byte(0) == 'd' || byte(0) == 'D') {
        take();
      }
    }

    std::string text = slice(start);
    if (error_.message.empty() &&
        (is_letter(byte(0)) || is_digit(byte(0)))) {
      fail("Invalid numeric literal");
    }
    if (error_.message.empty() && kind != Tok::Int && separated) {
      fail("Digit separators are only supported in Int literals");
    }
    if (kind == Tok::Int && overflow) {
      fail("Integer literal out of range");
    }
    // Canonical decimal spelling also serves const generic arguments and the
    // existing bytecode encoder; ordinary literals retain their text.
    if (kind == Tok::Int && (prefixed || separated)) {
      text = std::to_string(integer);
    }
    return Token{kind, std::move(text), start, line, column};
  }

  Token string_literal(int start, int line, int column) {
    if (byte(1) == '"' && byte(2) == '"') {
      take();
      take();
      take();
      const int content = offset_;
      while (byte(0) != -1 &&
             !(byte(0) == '"' && byte(1) == '"' && byte(2) == '"')) {
        take();
      }
      const std::string text(
          source_.substr(static_cast<std::size_t>(content),
                         static_cast<std::size_t>(offset_ - content)));
      if (byte(0) == -1) {
        fail("Unterminated raw string literal");
        error_.line = line;
        error_.column = column;
      } else {
        take();
        take();
        take();
      }
      return Token{Tok::String, text, start, line, column};
    }

    take();
    std::string text;
    while (byte(0) != '"' && error_.message.empty()) {
      const int ch = byte(0);
      if (ch == -1 || ch == '\n' || ch == '\r') {
        fail("Unterminated string literal");
      } else if (ch == '\\') {
        take();
        const int escaped = byte(0);
        if (escaped == '"') {
          text += '"';
        } else if (escaped == '\\') {
          text += '\\';
        } else if (escaped == 'n') {
          text += '\n';
        } else if (escaped == 'r') {
          text += '\r';
        } else if (escaped == 't') {
          text += '\t';
        } else {
          fail("Unknown string escape");
        }
        if (error_.message.empty()) { take(); }
      } else {
        text.push_back(static_cast<char>(ch));
        take();
      }
    }
    if (error_.message.empty()) { take(); }
    return Token{Tok::String, std::move(text), start, line, column};
  }

  std::string_view source_;
  int offset_ = 0;
  int line_ = 1;
  int column_ = 1;
  LexError error_;
};

}  // namespace

const char* token_name(Tok kind) noexcept {
  switch (kind) {
    case Tok::Eof:
      return "EOF";
    case Tok::Id:
      return "ID";
    case Tok::Int:
      return "INT";
    case Tok::Float:
      return "FLOAT";
    case Tok::Double:
      return "DOUBLE";
    case Tok::String:
      return "STRING";
    case Tok::Var:
      return "var";
    case Tok::Val:
      return "val";
    case Tok::Def:
      return "def";
    case Tok::Extern:
      return "extern";
    case Tok::Module:
      return "module";
    case Tok::Import:
      return "import";
    case Tok::Export:
      return "export";
    case Tok::From:
      return "from";
    case Tok::As:
      return "as";
    case Tok::Type:
      return "type";
    case Tok::Data:
      return "data";
    case Tok::Enum:
      return "enum";
    case Tok::Record:
      return "record";
    case Tok::Trait:
      return "trait";
    case Tok::Implement:
      return "implement";
    case Tok::Operator:
      return "operator";
    case Tok::For:
      return "for";
    case Tok::In:
      return "in";
    case Tok::New:
      return "new";
    case Tok::Return:
      return "return";
    case Tok::Break:
      return "break";
    case Tok::Continue:
      return "continue";
    case Tok::Match:
      return "match";
    case Tok::Case:
      return "case";
    case Tok::And:
      return "and";
    case Tok::Or:
      return "or";
    case Tok::Not:
      return "not";
    case Tok::While:
      return "while";
    case Tok::If:
      return "if";
    case Tok::Else:
      return "else";
    case Tok::Print:
      return "print";
    case Tok::TInt:
      return "Int";
    case Tok::TFloat:
      return "Float";
    case Tok::TDouble:
      return "Double";
    case Tok::TBool:
      return "Bool";
    case Tok::TString:
      return "String";
    case Tok::TUnit:
      return "Unit";
    case Tok::Array:
      return "Array";
    case Tok::True:
      return "true";
    case Tok::False:
      return "false";
    case Tok::Unit:
      return "unit";
    case Tok::At:
      return "@";
    case Tok::LParen:
      return "(";
    case Tok::RParen:
      return ")";
    case Tok::LBrace:
      return "{";
    case Tok::RBrace:
      return "}";
    case Tok::LBracket:
      return "[";
    case Tok::RBracket:
      return "]";
    case Tok::Semicolon:
      return ";";
    case Tok::Comma:
      return ",";
    case Tok::Dot:
      return ".";
    case Tok::Colon:
      return ":";
    case Tok::Assign:
      return "=";
    case Tok::Dollar:
      return "$";
    case Tok::Pipe:
      return "|";
    case Tok::Amp:
      return "&";
    case Tok::Caret:
      return "^";
    case Tok::Tilde:
      return "~";
    case Tok::Plus:
      return "+";
    case Tok::Minus:
      return "-";
    case Tok::Star:
      return "*";
    case Tok::Slash:
      return "/";
    case Tok::Percent:
      return "%";
    case Tok::Lt:
      return "<";
    case Tok::Gt:
      return ">";
    case Tok::EqEq:
      return "==";
    case Tok::NotEq:
      return "!=";
    case Tok::Le:
      return "<=";
    case Tok::Ge:
      return ">=";
    case Tok::PlusAssign:
      return "+=";
    case Tok::Arrow:
      return "->";
    case Tok::FatArrow:
      return "=>";
    case Tok::PipeGreater:
      return "|>";
    case Tok::Shr:
      return ">>";
    case Tok::Shl:
      return "<<";
    case Tok::Ellipsis:
      return "...";
  }
  return "EOF";
}

bool is_contextual_declaration_keyword(Tok kind) noexcept {
  return kind == Tok::Data || kind == Tok::Enum || kind == Tok::Record;
}

LexResult lex(std::string_view source) { return LexerImpl(source).run(); }

}  // namespace mulang_frontend
