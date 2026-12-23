#include "ir/parser.hpp"

#include <cctype>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mulang::accel::ir {
namespace {

enum class TokenKind {
  Identifier,
  PercentName,
  AtName,
  Integer,
  Colon,
  Comma,
  Equal,
  LBrace,
  RBrace,
  Newline,
  End,
  Other,
};

struct Token {
  TokenKind kind = TokenKind::End;
  std::string text;
  Location location;
};

class Lexer {
public:
  Lexer(std::string_view source, std::string file)
      : source_(source), file_(std::move(file)) {}

  Token next() {
    while (offset_ < source_.size()) {
      const char ch = source_[offset_];
      if (ch == ' ' || ch == '\t' || ch == '\r') {
        ++offset_;
        ++column_;
        continue;
      }
      if (ch == '\n') {
        ++offset_;
        Token token{TokenKind::Newline, "\\n", location()};
        ++line_;
        column_ = 1;
        return token;
      }
      if (ch == '/' && offset_ + 1 < source_.size() &&
          source_[offset_ + 1] == '/') {
        while (offset_ < source_.size() && source_[offset_] != '\n') {
          ++offset_;
          ++column_;
        }
        continue;
      }

      const Location start = location();
      if (ch == '%')
        return read_prefixed(TokenKind::PercentName);
      if (ch == '@')
        return read_prefixed(TokenKind::AtName);
      if (std::isalpha(static_cast<unsigned char>(ch)) || ch == '_') {
        return read_identifier();
      }
      if (std::isdigit(static_cast<unsigned char>(ch))) {
        return read_number();
      }

      ++offset_;
      ++column_;
      switch (ch) {
      case ':':
        return Token{TokenKind::Colon, ":", start};
      case ',':
        return Token{TokenKind::Comma, ",", start};
      case '=':
        return Token{TokenKind::Equal, "=", start};
      case '{':
        return Token{TokenKind::LBrace, "{", start};
      case '}':
        return Token{TokenKind::RBrace, "}", start};
      default:
        return Token{TokenKind::Other, std::string(1, ch), start};
      }
    }

    return Token{TokenKind::End, {}, location()};
  }

private:
  Location location() const { return {file_, line_, column_}; }

  Token read_prefixed(TokenKind kind) {
    const Location start = location();
    const std::size_t begin = offset_;
    ++offset_;
    ++column_;
    while (offset_ < source_.size()) {
      const char ch = source_[offset_];
      if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' ||
          ch == '.' || ch == '$') {
        ++offset_;
        ++column_;
      } else {
        break;
      }
    }
    return Token{kind, std::string(source_.substr(begin, offset_ - begin)),
                 start};
  }

  Token read_identifier() {
    const Location start = location();
    const std::size_t begin = offset_;
    while (offset_ < source_.size()) {
      const char ch = source_[offset_];
      if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' ||
          ch == '.' || ch == '-') {
        ++offset_;
        ++column_;
      } else {
        break;
      }
    }
    return Token{TokenKind::Identifier,
                 std::string(source_.substr(begin, offset_ - begin)), start};
  }

  Token read_number() {
    const Location start = location();
    const std::size_t begin = offset_;
    while (offset_ < source_.size()) {
      const char ch = source_[offset_];
      if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '.' ||
          ch == '_') {
        ++offset_;
        ++column_;
      } else {
        break;
      }
    }
    return Token{TokenKind::Integer,
                 std::string(source_.substr(begin, offset_ - begin)), start};
  }

  std::string_view source_;
  std::string file_;
  std::size_t offset_ = 0;
  std::size_t line_ = 1;
  std::size_t column_ = 1;
};

class Parser {
public:
  Parser(std::string_view source, IRContext &context, std::string file)
      : lexer_(source, std::move(file)), context_(context) {
    advance();
  }

  ParseResult run() {
    ParseResult result;
    result.module = std::make_unique<Module>(context_);
    if (!expect_identifier("module", "expected 'module'")) {
      result.errors = std::move(errors_);
      return result;
    }
    if (!expect(TokenKind::LBrace, "expected '{' after module")) {
      result.errors = std::move(errors_);
      return result;
    }
    skip_newlines();
    parse_block(result.module->entry_block(), {});
    if (!expect(TokenKind::RBrace, "expected '}' after module")) {
      recover_line();
    }
    skip_newlines();
    if (current_.kind != TokenKind::End) {
      error(current_, "unexpected tokens after module");
    }
    result.errors = std::move(errors_);
    return result;
  }

private:
  using Environment = std::unordered_map<std::string, Value>;

  void advance() {
    if (lookahead_.has_value()) {
      current_ = *lookahead_;
      lookahead_.reset();
    } else {
      current_ = lexer_.next();
    }
  }

  const Token &peek_token() {
    if (!lookahead_.has_value())
      lookahead_ = lexer_.next();
    return *lookahead_;
  }

  bool expect(TokenKind kind, std::string message) {
    if (current_.kind != kind) {
      error(current_, std::move(message));
      return false;
    }
    advance();
    return true;
  }

  bool expect_identifier(std::string_view spelling, std::string message) {
    if (current_.kind != TokenKind::Identifier || current_.text != spelling) {
      error(current_, std::move(message));
      return false;
    }
    advance();
    return true;
  }

  void error(const Token &token, std::string message) {
    errors_.push_back(ParseError{std::move(message), token.location});
  }

  void skip_newlines() {
    while (current_.kind == TokenKind::Newline)
      advance();
  }

  void recover_line() {
    while (current_.kind != TokenKind::Newline &&
           current_.kind != TokenKind::RBrace &&
           current_.kind != TokenKind::End) {
      advance();
    }
    skip_newlines();
  }

  Value lookup(const Environment &environment, const std::string &name) {
    const auto it = environment.find(name);
    if (it == environment.end()) {
      error(current_, "unknown SSA value '%" + name + "'");
      return {};
    }
    return it->second;
  }

  std::string parse_type_text() {
    std::string type;
    while (current_.kind != TokenKind::Newline &&
           current_.kind != TokenKind::LBrace &&
           current_.kind != TokenKind::RBrace &&
           current_.kind != TokenKind::End) {
      type += current_.text;
      advance();
    }
    return type;
  }

  std::vector<Type> parse_type_list() {
    std::vector<Type> types;
    std::string spelling;
    int nesting = 0;
    while (current_.kind != TokenKind::Newline &&
           current_.kind != TokenKind::LBrace &&
           current_.kind != TokenKind::RBrace &&
           current_.kind != TokenKind::End) {
      if (current_.kind == TokenKind::Comma && nesting == 0) {
        if (!spelling.empty()) {
          types.push_back(Type::from_spelling(spelling));
          spelling.clear();
        }
        advance();
        continue;
      }
      if (current_.kind == TokenKind::Other) {
        if (current_.text == "<" || current_.text == "(" ||
            current_.text == "[")
          ++nesting;
        else if ((current_.text == ">" || current_.text == ")" ||
                  current_.text == "]") &&
                 nesting > 0)
          --nesting;
      }
      spelling += current_.text;
      advance();
    }
    if (!spelling.empty())
      types.push_back(Type::from_spelling(spelling));
    return types;
  }
  std::string parse_attribute_value() {
    std::string value;
    int nesting = 0;
    while (current_.kind != TokenKind::RBrace &&
           current_.kind != TokenKind::Newline &&
           current_.kind != TokenKind::End) {
      if (current_.kind == TokenKind::Other) {
        if (current_.text == "[" || current_.text == "(" ||
            current_.text == "<")
          ++nesting;
        else if ((current_.text == "]" || current_.text == ")" ||
                  current_.text == ">") &&
                 nesting > 0)
          --nesting;
      }
      if (current_.kind == TokenKind::Comma && nesting == 0)
        break;
      value += current_.text;
      advance();
    }
    return value;
  }

  std::vector<std::pair<std::string, std::string>> parse_attribute_values() {
    std::vector<std::pair<std::string, std::string>> values;
    if (current_.kind != TokenKind::LBrace ||
        peek_token().kind != TokenKind::Identifier)
      return values;
    advance();
    while (current_.kind != TokenKind::RBrace && current_.kind != TokenKind::End) {
      if (current_.kind == TokenKind::Comma) {
        advance();
        continue;
      }
      if (current_.kind != TokenKind::Identifier) {
        error(current_, "expected SIR attribute name");
        recover_line();
        return values;
      }
      const std::string name = current_.text;
      advance();
      if (!expect(TokenKind::Equal, "expected '=' after SIR attribute name"))
        return values;
      values.emplace_back(name, parse_attribute_value());
    }
    expect(TokenKind::RBrace, "expected '}' after SIR attributes");
    return values;
  }

  void parse_attributes(Operation &operation) {
    for (auto &attribute : parse_attribute_values())
      operation.add_attribute(std::move(attribute.first),
                              std::move(attribute.second));
  }

  std::string parse_cir_reference() {
    std::string reference = current_.text;
    advance();
    if (current_.kind != TokenKind::Other || current_.text != "(")
      return reference;

    int nesting = 0;
    while (current_.kind != TokenKind::End) {
      reference += current_.text;
      if (current_.kind == TokenKind::Other && current_.text == "(")
        ++nesting;
      else if (current_.kind == TokenKind::Other && current_.text == ")") {
        --nesting;
        advance();
        if (nesting == 0)
          break;
        continue;
      }
      advance();
    }
    return reference;
  }


  void parse_block(Block &block, Environment environment) {
    while (current_.kind != TokenKind::RBrace &&
           current_.kind != TokenKind::End) {
      if (current_.kind == TokenKind::Newline) {
        advance();
        continue;
      }
      parse_operation(block, environment);
      if (!errors_.empty() && current_.kind != TokenKind::Newline &&
          current_.kind != TokenKind::RBrace &&
          current_.kind != TokenKind::End) {
        recover_line();
      }
    }
  }

  void parse_operation(Block &block, Environment &environment) {
    std::vector<std::string> result_names;
    if (current_.kind == TokenKind::PercentName) {
      result_names.push_back(current_.text.substr(1));
      advance();
      while (current_.kind == TokenKind::Comma) {
        advance();
        if (current_.kind != TokenKind::PercentName) {
          error(current_, "expected SSA result after ','");
          return;
        }
        result_names.push_back(current_.text.substr(1));
        advance();
      }
      if (!expect(TokenKind::Equal, "expected '=' after SSA result"))
        return;
    }

    if (current_.kind != TokenKind::Identifier) {
      error(current_, "expected operation name");
      recover_line();
      return;
    }
    const Location location = current_.location;
    const std::string operation_name = current_.text;
    advance();

    std::string symbol;
    if (current_.kind == TokenKind::AtName) {
      symbol = current_.text.substr(1);
      advance();
    }

    std::vector<Value> operands;
    std::vector<std::string> generic_arguments;
    Type type_annotation;
    std::vector<Type> result_types;
    std::vector<std::pair<std::string, std::string>> pending_attributes;
    bool parse_type = false;
    auto consume_type = [&]() {
      const auto parsed = parse_type_list();
      if (!parsed.empty()) {
        result_types = parsed;
        type_annotation = parsed.front();
      }
      parse_type = true;
    };
    while (current_.kind != TokenKind::Newline &&
           current_.kind != TokenKind::RBrace &&
           current_.kind != TokenKind::End) {
      if (current_.kind == TokenKind::LBrace) {
        if (peek_token().kind == TokenKind::Identifier) {
          pending_attributes = parse_attribute_values();
          continue;
        }
        break;
      }
      if (current_.kind == TokenKind::Comma) {
        advance();
        continue;
      }
      if (current_.kind == TokenKind::Colon) {
        advance();
        consume_type();
        break;
      }
      if (current_.kind == TokenKind::PercentName) {
        operands.push_back(lookup(environment, current_.text.substr(1)));
        advance();
        continue;
      }
      if (current_.kind == TokenKind::Identifier &&
          current_.text == "cir" && peek_token().kind == TokenKind::Other &&
          peek_token().text == "(") {
        generic_arguments.push_back(parse_cir_reference());
        continue;
      }
      generic_arguments.push_back(current_.text);
      advance();
    }

    if (result_names.empty() && !parse_type)
      result_types.clear();
    if (result_names.size() != result_types.size() && !result_types.empty()) {
      if (result_types.size() == 1)
        result_types.assign(result_names.size(), result_types.front());
      else
        error(current_, "number of SIR result types does not match results");
    }
    Operation &operation = block.create_operation(
        operation_name, operands, result_types, location, std::move(symbol));
    for (std::string argument : generic_arguments) {
      operation.add_generic_argument(std::move(argument));
    }
    for (auto &attribute : pending_attributes)
      operation.add_attribute(std::move(attribute.first),
                              std::move(attribute.second));
    parse_attributes(operation);
    if (type_annotation.valid() && result_names.empty()) {
      operation.set_type_annotation(type_annotation);
    }
    // An operation's result is visible after its regions, not within them.
    while (current_.kind == TokenKind::LBrace) {
      advance();
      Region &region = operation.add_region();
      Block &nested_block = region.add_block();
      skip_newlines();
      parse_block(nested_block, environment);
      if (!expect(TokenKind::RBrace, "expected '}' after operation region")) {
        recover_line();
        return;
      }
      if (current_.kind != TokenKind::Identifier || current_.text != "else")
        break;
      advance();
      if (current_.kind != TokenKind::LBrace) {
        error(current_, "expected '{' after else");
        return;
      }
    }
    for (std::size_t i = 0; i < result_names.size(); ++i) {
      operation.result(i).set_name(result_names[i]);
      environment.emplace(result_names[i], operation.result(i));
    }
    if (current_.kind == TokenKind::Newline)
      advance();
  }

  Lexer lexer_;
  IRContext &context_;
  Token current_;
  std::optional<Token> lookahead_;
  std::vector<ParseError> errors_;
};

} // namespace

ParseResult parse_ir(std::string_view source, IRContext &context,
                     std::string file) {
  return Parser(source, context, std::move(file)).run();
}

} // namespace mulang::accel::ir
