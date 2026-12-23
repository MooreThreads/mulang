#include "mulang_frontend/parser.hpp"

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "mulang_frontend/lexer.hpp"

namespace mulang_frontend {
namespace {

bool is_builtin_type_token(Tok kind) {
  switch (kind) {
    case Tok::TInt:
    case Tok::TFloat:
    case Tok::TDouble:
    case Tok::TBool:
    case Tok::TString:
    case Tok::TUnit:
    case Tok::Array:
      return true;
    default:
      return false;
  }
}

Tag builtin_type_tag(Tok kind) {
  switch (kind) {
    case Tok::TInt:
      return Tag::TIntType;
    case Tok::TFloat:
      return Tag::TFloatType;
    case Tok::TDouble:
      return Tag::TDoubleType;
    case Tok::TBool:
      return Tag::TBoolType;
    case Tok::TString:
      return Tag::TStringType;
    case Tok::TUnit:
      return Tag::TUnitType;
    default:
      return Tag::Error;
  }
}

int precedence(Tok kind) {
  switch (kind) {
    case Tok::PipeGreater:
      return 1;
    case Tok::Or:
      return 2;
    case Tok::And:
      return 3;
    case Tok::Lt:
    case Tok::Le:
    case Tok::Gt:
    case Tok::Ge:
    case Tok::EqEq:
    case Tok::NotEq:
      return 5;
    case Tok::Pipe:
      return 6;
    case Tok::Caret:
      return 7;
    case Tok::Amp:
      return 8;
    case Tok::Shl:
    case Tok::Shr:
      return 9;
    case Tok::Plus:
    case Tok::Minus:
      return 10;
    case Tok::Star:
    case Tok::Slash:
    case Tok::Percent:
      return 11;
    default:
      return 0;
  }
}

const char* binop_text(Tok kind) {
  switch (kind) {
    case Tok::Plus:
      return "Add";
    case Tok::Minus:
      return "Sub";
    case Tok::Star:
      return "Mul";
    case Tok::Slash:
      return "Div";
    case Tok::Percent:
      return "Mod";
    case Tok::Amp:
      return "BitAnd";
    case Tok::Pipe:
      return "BitOr";
    case Tok::Caret:
      return "BitXor";
    case Tok::Shl:
      return "Shl";
    case Tok::Shr:
      return "GtGt";
    case Tok::PipeGreater:
      return "Pipe";
    case Tok::And:
      return "And";
    case Tok::Or:
      return "Or";
    case Tok::Lt:
      return "Lt";
    case Tok::Le:
      return "Le";
    case Tok::Gt:
      return "Gt";
    case Tok::Ge:
      return "Ge";
    case Tok::EqEq:
      return "Eq";
    case Tok::NotEq:
      return "Ne";
    default:
      return "";
  }
}

const char* operator_name(Tok kind) {
  switch (kind) {
    case Tok::Plus:
      return "__add__";
    case Tok::Minus:
      return "__sub__";
    case Tok::Star:
      return "__mul__";
    case Tok::Slash:
      return "__div__";
    case Tok::Percent:
      return "__mod__";
    case Tok::Amp:
      return "__and__";
    case Tok::Pipe:
      return "__or__";
    case Tok::Caret:
      return "__xor__";
    case Tok::Shl:
      return "__lshift__";
    case Tok::Shr:
      return "__rshift__";
    case Tok::Tilde:
      return "__invert__";
    case Tok::Lt:
      return "__lt__";
    case Tok::Le:
      return "__le__";
    case Tok::Gt:
      return "__gt__";
    case Tok::Ge:
      return "__ge__";
    case Tok::EqEq:
      return "__eq__";
    case Tok::NotEq:
      return "__ne__";
    default:
      return "";
  }
}

SourceSpan span_of(const Token& token) {
  SourceSpan span;
  span.line = token.line;
  span.column = token.column;
  span.offset = token.offset;
  span.end_line = token.end_line;
  span.end_column = token.end_column;
  span.end_offset = token.end_offset;
  return span;
}

bool is_builtin_type_text(const std::string& text) {
  return text == "Int" || text == "Float" || text == "Double" ||
         text == "Bool" || text == "String" || text == "Unit";
}

class ParserImpl {
 public:
  ParserImpl(std::vector<Token> tokens, LexError lex_error, Arena& arena)
      : tokens_(std::move(tokens)), arena_(arena) {
    error_.message = std::move(lex_error.message);
    error_.line = lex_error.line;
    error_.column = lex_error.column;
  }

  ParseError take_error() const { return error_; }

  // Track the first token of the construct currently being parsed so every
  // node carries a useful source span for checker diagnostics.
  class SpanGuard {
   public:
    explicit SpanGuard(ParserImpl* parser) : parser_(parser) {
      saved_ = parser_->span_start_;
      saved_active_ = parser_->span_active_;
      parser_->span_start_ = span_of(parser_->peek());
      parser_->span_active_ = true;
    }
    ~SpanGuard() {
      parser_->span_start_ = saved_;
      parser_->span_active_ = saved_active_;
    }
    SpanGuard(const SpanGuard&) = delete;
    SpanGuard& operator=(const SpanGuard&) = delete;

   private:
    ParserImpl* parser_;
    SourceSpan saved_;
    bool saved_active_ = false;
  };

  NodeId program() {
    SpanGuard span_guard(this);
    std::vector<NodeId> values;
    while (!at(Tok::Eof) && error_.ok()) { values.push_back(statement()); }
    return list(values);
  }

 private:
  const Token& peek() const { return tokens_[position_]; }

  bool at(Tok kind) const {
    const Tok actual = peek().kind;
    return actual == kind ||
           (kind == Tok::Id && is_contextual_declaration_keyword(actual));
  }

  bool ahead(Tok kind) const {
    if (position_ + 1 >= tokens_.size()) { return false; }
    return tokens_[position_ + 1].kind == kind;
  }

  Token take() {
    const Token token = peek();
    last_span_ = span_of(token);
    if (position_ + 1 < tokens_.size()) { position_ += 1; }
    return token;
  }

  bool accept(Tok kind) {
    if (at(kind) && error_.ok()) {
      take();
      return true;
    }
    return false;
  }

  void fail(const std::string& message) {
    if (error_.ok()) {
      error_.message = message;
      error_.line = peek().line;
      error_.column = peek().column;
    }
    position_ = tokens_.size() - 1;
  }

  Token expect(Tok kind) {
    const Token token = peek();
    if (!accept(kind)) {
      fail(std::string("Expected ") + token_name(kind) + ", found " +
           token_name(token.kind));
    }
    return token;
  }

  SourceSpan current_span() const {
    SourceSpan span = span_active_ ? span_start_ : last_span_;
    if (last_span_.offset >= span.offset) {
      span.end_line = last_span_.end_line;
      span.end_column = last_span_.end_column;
      span.end_offset = last_span_.end_offset;
    } else {
      span.end_line = span.line;
      span.end_column = span.column;
      span.end_offset = span.offset;
    }
    return span;
  }

  NodeId node(Tag tag, std::string text, std::vector<NodeId> children) {
    return arena_.add(tag, std::move(text), std::move(children),
                      current_span());
  }

  NodeId leaf(Tag tag, std::string text) {
    return arena_.add(tag, std::move(text), current_span());
  }

  NodeId list(const std::vector<NodeId>& values) {
    return node(Tag::List, "", values);
  }

  NodeId none() { return leaf(Tag::None, ""); }
  NodeId some(NodeId value) { return node(Tag::Some, "", {value}); }

  NodeId kind_node() {
    if (accept(Tok::Var)) { return leaf(Tag::Mutable, ""); }
    return leaf(Tag::Immutable, "");
  }

  NodeId path() {
    std::vector<NodeId> parts;
    parts.push_back(leaf(Tag::Name, expect(Tok::Id).text));
    while (accept(Tok::Dot)) {
      parts.push_back(leaf(Tag::Name, expect(Tok::Id).text));
    }
    return list(parts);
  }

  NodeId generic_params() {
    std::vector<NodeId> values;
    if (accept(Tok::LBracket)) {
      if (!at(Tok::RBracket)) {
        bool more = true;
        while (more && error_.ok()) {
          const std::string name = expect(Tok::Id).text;
          Tag tag = Tag::TypeParam;
          std::vector<NodeId> bounds;
          if (accept(Tok::Colon)) {
            if (at(Tok::TInt) && !ahead(Tok::Pipe)) {
              take();
              tag = Tag::IntParam;
              if (accept(Tok::Ellipsis)) { tag = Tag::IntPackParam; }
            } else {
              bounds.push_back(typ());
            }
          }
          values.push_back(node(tag, name, std::move(bounds)));
          more = accept(Tok::Comma);
        }
      }
      expect(Tok::RBracket);
    }
    return list(values);
  }

  NodeId type_arg() {
    const auto math = [](Tok op) {
      return op == Tok::Plus || op == Tok::Minus || op == Tok::Star ||
             op == Tok::Slash || op == Tok::Percent;
    };
    // Device tensor layouts use expression-shaped arguments such as
    // `[_] : [1]`. Keep them as constant arguments so the accelerator checker
    // can validate the surrounding gtensor signature without pretending that
    // a layout is a runtime type.
    if (at(Tok::LBracket)) {
      return node(Tag::ConstArg, "", {expression(0)});
    }
    bool arithmetic_paren = false;
    if (at(Tok::LParen)) {
      int depth = 0;
      for (std::size_t look = position_; look < tokens_.size(); ++look) {
        const auto tok = tokens_[look].kind;
        if (tok == Tok::LParen)
          ++depth;
        if (tok == Tok::RParen) {
          --depth;
          if (depth == 0)
            break;
        }
        if (tok == Tok::Int || math(tok))
          arithmetic_paren = true;
      }
    }
    if (arithmetic_paren ||
        ((at(Tok::Int) || at(Tok::Id)) && math(tokens_[position_ + 1].kind)) ||
        (at(Tok::Minus) && math(tokens_[position_ + 2].kind)))
      return node(Tag::ConstArg, "",
                  {node(Tag::ConstExpr, "", {expression(0)})});
    if (at(Tok::Int) || at(Tok::Minus)) {
      std::string sign;
      if (accept(Tok::Minus)) { sign = "-"; }
      const NodeId value = leaf(Tag::ConstInt, sign + expect(Tok::Int).text);
      return node(Tag::ConstArg, "", {value});
    }
    if (at(Tok::Id) && ahead(Tok::Ellipsis)) {
      const std::string name = take().text;
      take();
      return node(Tag::ConstArg, "", {leaf(Tag::ConstPack, name)});
    }
    // Bare names in generic argument position use the legacy ConstName tag.
    if (at(Tok::Id) && !ahead(Tok::Dot) && !ahead(Tok::LBracket) &&
        !ahead(Tok::Pipe) && !ahead(Tok::Arrow)) {
      return node(Tag::ConstArg, "",
                  {leaf(Tag::ConstName, take().text)});
    }
    return node(Tag::TypeArg, "", {typ()});
  }

  NodeId type_args() {
    std::vector<NodeId> values;
    expect(Tok::LBracket);
    if (!at(Tok::RBracket)) {
      bool more = true;
      while (more && error_.ok()) {
        values.push_back(type_arg());
        more = accept(Tok::Comma);
      }
    }
    expect(Tok::RBracket);
    return list(values);
  }

  NodeId atomic_type() {
    SpanGuard span_guard(this);
    if (!error_.ok()) { return 0; }
    if (is_builtin_type_token(peek().kind) && peek().kind != Tok::Array) {
      const Tok kind = take().kind;
      return leaf(builtin_type_tag(kind), "");
    }
    if (accept(Tok::Array)) {
      expect(Tok::LBracket);
      const NodeId item = typ();
      expect(Tok::RBracket);
      return node(Tag::TArrayType, "", {item});
    }
    // Zero-argument function type: () -> T.  The empty parameter list is a
    // callable boundary, not a Unit parameter and not an empty tuple.
    if (at(Tok::LParen) && ahead(Tok::RParen)) {
      take();
      take();
      expect(Tok::Arrow);
      return node(Tag::TZeroFuncType, "", {typ()});
    }
    if (accept(Tok::LParen)) {
      const NodeId item = typ();
      expect(Tok::RParen);
      return item;
    }
    if (at(Tok::Id)) {
      const NodeId path_node = path();
      const std::vector<NodeId>& parts = arena_[path_node].children;
      const std::string name = arena_[parts.front()].text;
      if (at(Tok::LBracket)) {
        if (parts.size() == 1 && name == "Tuple") {
          // Tuple has only type arguments. Generic nominal applications keep
          // the legacy ambiguous ConstName representation for bare names.
          take();
          std::vector<NodeId> values;
          if (!at(Tok::RBracket)) {
            bool more = true;
            while (more && error_.ok()) {
              values.push_back(typ());
              more = accept(Tok::Comma);
            }
          }
          expect(Tok::RBracket);
          return node(Tag::TTupleType, "", {list(values)});
        }
        const NodeId args = type_args();
        if (parts.size() > 1) {
          return node(Tag::TQualifiedAppliedType, "", {path_node, args});
        }
        return node(Tag::TAppliedType, name, {args});
      }
      if (parts.size() > 1) {
        return node(Tag::TQualifiedType, "", {path_node});
      }
      return leaf(Tag::TNamedType, name);
    }
    fail(std::string("Expected type, found ") + token_name(peek().kind));
    return 0;
  }

  NodeId typ() {
    SpanGuard span_guard(this);
    NodeId left = atomic_type();
    if (at(Tok::Pipe)) {
      std::vector<NodeId> members;
      members.push_back(left);
      while (accept(Tok::Pipe)) { members.push_back(atomic_type()); }
      left = node(Tag::TUnionType, "", std::move(members));
    }
    if (accept(Tok::Arrow)) {
      return node(Tag::TFuncType, "", {left, typ()});
    }
    return left;
  }

  NodeId annotation() {
    if (accept(Tok::Colon)) { return some(typ()); }
    return none();
  }

  NodeId fields(bool variant) {
    SpanGuard span_guard(this);
    std::vector<NodeId> values;
    expect(Tok::LBrace);
    if (!at(Tok::RBrace)) {
      bool more = true;
      while (more && error_.ok()) {
        SpanGuard field_span(this);
        NodeId kind = leaf(Tag::Immutable, "");
        if (!variant) { kind = kind_node(); }
        const std::string name = expect(Tok::Id).text;
        expect(Tok::Colon);
        values.push_back(node(Tag::Field, name, {kind, typ()}));
        more = accept(Tok::Comma);
      }
    }
    expect(Tok::RBrace);
    return list(values);
  }

  NodeId params() {
    SpanGuard span_guard(this);
    std::vector<NodeId> values;
    expect(Tok::LParen);
    if (!at(Tok::RParen)) {
      bool more = true;
      while (more && error_.ok()) {
        SpanGuard param_span(this);
        const NodeId kind = kind_node();
        const std::string name = expect(Tok::Id).text;
        expect(Tok::Colon);
        values.push_back(node(Tag::Param, name, {kind, typ()}));
        more = accept(Tok::Comma);
        if (more && at(Tok::RParen)) { more = false; }
      }
    }
    expect(Tok::RParen);
    return list(values);
  }

  NodeId expressions(Tok close, bool nonempty, bool trailing) {
    std::vector<NodeId> values;
    if (nonempty || !at(close)) {
      bool more = true;
      while (more && error_.ok()) {
        values.push_back(expression(0));
        more = accept(Tok::Comma);
        if (trailing && at(close)) { more = false; }
      }
    }
    expect(close);
    return list(values);
  }

  NodeId primary() {
    SpanGuard span_guard(this);
    if (!error_.ok()) { return 0; }
    const Token token = take();
    switch (token.kind) {
      case Tok::Int:
        return leaf(Tag::EInt, token.text);
      case Tok::Float:
        return leaf(Tag::EFloat, token.text);
      case Tok::Double:
        return leaf(Tag::EDouble, token.text);
      case Tok::String:
        return leaf(Tag::EString, token.text);
      case Tok::True:
      case Tok::False:
        return leaf(Tag::EBool, token.text);
      case Tok::Unit:
        return leaf(Tag::EUnit, "");
      case Tok::Id:
      case Tok::Data:
      case Tok::Enum:
      case Tok::Record:
      case Tok::TInt:
      case Tok::TFloat:
      case Tok::TDouble:
      case Tok::TBool:
      case Tok::TString:
      case Tok::TUnit:
      case Tok::Array:
        return leaf(Tag::EVar, token.text);
      case Tok::LBracket: {
        NodeId shape = expressions(Tok::RBracket, true, true);
        if (accept(Tok::Colon)) {
          expect(Tok::LBracket);
          NodeId strides = expressions(Tok::RBracket, true, true);
          return node(Tag::EArrayLiteral, "", {shape, strides});
        }
        return node(Tag::EArrayLiteral, "", {shape});
      }
      case Tok::LParen: {
        const NodeId first = expression(0);
        if (accept(Tok::Comma)) {
          std::vector<NodeId> items;
          items.push_back(first);
          if (!at(Tok::RParen)) {
            bool more = true;
            while (more && error_.ok()) {
              items.push_back(expression(0));
              more = accept(Tok::Comma);
              if (at(Tok::RParen)) { more = false; }
            }
          }
          expect(Tok::RParen);
          return node(Tag::ETupleLiteral, "", {list(items)});
        }
        expect(Tok::RParen);
        return first;
      }
      case Tok::New: {
        expect(Tok::Array);
        expect(Tok::LBracket);
        const NodeId item = typ();
        expect(Tok::RBracket);
        expect(Tok::LParen);
        const NodeId size = expression(0);
        NodeId init = none();
        if (accept(Tok::Comma)) { init = some(expression(0)); }
        expect(Tok::RParen);
        return node(Tag::ENewArray, "", {item, size, init});
      }
      case Tok::Match:
        return match_expression();
      default:
        break;
    }
    if (error_.ok()) {
      fail(std::string("Expected expression, found ") + token_name(token.kind));
      error_.line = token.line;
      error_.column = token.column;
    }
    return 0;
  }

  // Expression-position match: cases produce a result expression.
  NodeId match_expression() {
    const NodeId scrutinee = expression(0);
    expect(Tok::LBrace);
    std::vector<NodeId> cases;
    while (at(Tok::Case) && error_.ok()) {
      SpanGuard case_span(this);
      take();
      const NodeId pattern_node = pattern(false);
      expect(Tok::FatArrow);
      const NodeId result = expression(0);
      expect(Tok::Semicolon);
      cases.push_back(
          node(Tag::MatchExprCase, "", {pattern_node, result}));
    }
    if (cases.empty()) { fail("Expected at least one match case"); }
    expect(Tok::RBrace);
    return node(Tag::EMatch, "", {scrutinee, list(cases)});
  }

  NodeId expression(int minimum) {
    SpanGuard span_guard(this);
    if (!error_.ok()) { return 0; }
    if (at(Tok::Id) && ahead(Tok::Ellipsis)) {
      const std::string name = take().text;
      take();
      return leaf(Tag::EPackArgument, name);
    }
    if (at(Tok::Dollar) && minimum == 0) {
      take();
      if (at(Tok::LParen) && ahead(Tok::RParen)) {
        take();
        take();
        expect(Tok::FatArrow);
        return node(Tag::EZeroLambda, "", {expression(0)});
      }
      const NodeId kind = kind_node();
      const std::string name = expect(Tok::Id).text;
      const NodeId type = annotation();
      expect(Tok::FatArrow);
      const NodeId param = node(Tag::LambdaParam, name, {kind, type});
      return node(Tag::ELambda, "", {param, expression(0)});
    }

    NodeId left = 0;
    if (at(Tok::Not) && minimum <= 4) {
      take();
      left = node(Tag::EUnaryOp, "Not", {expression(4)});
    } else if (at(Tok::Minus) || at(Tok::Tilde)) {
      const Tok op = take().kind;
      const char* name = op == Tok::Tilde ? "BitNot" : "Neg";
      left = node(Tag::EUnaryOp, name, {expression(12)});
    } else {
      left = primary();
    }

    bool scanning = true;
    while (scanning && error_.ok()) {
      const Tok op = peek().kind;
      if (op == Tok::LParen && minimum <= 13) {
        take();
        std::vector<NodeId> args;
        if (!at(Tok::RParen)) {
          bool more = true;
          while (more && error_.ok()) {
            if (at(Tok::Id) && ahead(Tok::Assign)) {
              const std::string name = take().text;
              take();
              args.push_back(node(Tag::NamedArg, name, {expression(0)}));
            } else {
              args.push_back(node(Tag::PositionalArg, "", {expression(0)}));
            }
            more = accept(Tok::Comma);
          }
        }
        expect(Tok::RParen);
        left = node(Tag::ECall, "", {left, list(args)});
      } else if (op == Tok::LBracket && minimum <= 13) {
        take();
        NodeId indices;
        if (accept(Tok::Colon)) {
          expect(Tok::RBracket);
          indices = list({});
        } else {
          indices = expressions(Tok::RBracket, false, false);
        }
        left = node(Tag::ESubscript, "",
                    {left, indices});
      } else if (op == Tok::Dot && minimum <= 13) {
        take();
        left = node(Tag::EFieldAccess, expect(Tok::Id).text, {left});
      } else {
        const int priority = precedence(op);
        if (priority > 0 && priority >= minimum) {
          take();
          left = node(Tag::EBinOp, binop_text(op),
                      {left, expression(priority + 1)});
        } else {
          scanning = false;
        }
      }
    }

    if (minimum == 0 && accept(Tok::If)) {
      const NodeId condition = expression(1);
      expect(Tok::Else);
      // Condition first in the AST matches its evaluation order.
      return node(Tag::EConditional, "",
                  {condition, left, expression(0)});
    }
    return left;
  }

  // Pattern parsing.  binding_context distinguishes constructor names from
  // fresh local bindings in field and tuple positions; the top level of a case
  // still interprets bare names as constructors, including inside grouping.
  NodeId pattern(bool binding_context) {
    SpanGuard span_guard(this);
    if (!error_.ok()) { return 0; }
    if (at(Tok::Id) && peek().text == "_") {
      take();
      if (accept(Tok::Colon)) return node(Tag::PTypeBind, "_", {typ()});
      return leaf(Tag::PWildcard, "");
    }
    if (at(Tok::Int)) {
      return leaf(Tag::PInt, take().text);
    }
    if (at(Tok::Minus) && ahead(Tok::Int)) {
      take();
      return leaf(Tag::PInt, "-" + take().text);
    }
    if (at(Tok::String)) {
      return leaf(Tag::PString, take().text);
    }
    if (at(Tok::True) || at(Tok::False)) {
      return leaf(Tag::PBool, take().text);
    }
    if (at(Tok::Unit)) {
      take();
      return leaf(Tag::PUnit, "");
    }
    if (at(Tok::LParen)) {
      take();
      const NodeId first = pattern(true);
      if (!accept(Tok::Comma)) {
        expect(Tok::RParen);
        // Parentheses preserve the surrounding binding context. The first
        // item was parsed in binding context in case this became a tuple.
        if (!binding_context && arena_[first].tag == Tag::PBind) {
          return node(Tag::PConstructor, arena_[first].text, {list({})});
        }
        return first;
      }
      std::vector<NodeId> items;
      items.push_back(first);
      if (!at(Tok::RParen)) {
        bool trailing = false;
        while (error_.ok()) {
          items.push_back(pattern(true));
          if (!accept(Tok::Comma)) { break; }
          if (at(Tok::RParen)) {
            trailing = items.size() > 1;
            break;
          }
        }
        if (trailing) {
          fail("Tuple pattern does not accept a trailing comma");
        }
      }
      expect(Tok::RParen);
      return node(Tag::PTuple, "", {list(items)});
    }
    if (at(Tok::Id)) {
      std::string name = expect(Tok::Id).text;
      while (accept(Tok::Dot)) {
        name += ".";
        name += expect(Tok::Id).text;
      }
      if (accept(Tok::Colon)) {
        if (name.find('.') != std::string::npos) {
          fail("Type pattern binding must be a local name");
          return 0;
        }
        return node(Tag::PTypeBind, name, {typ()});
      }
      if (binding_context && name.find('.') == std::string::npos &&
          !at(Tok::LBrace)) {
        return leaf(Tag::PBind, name);
      }
      std::vector<NodeId> pattern_fields;
      if (accept(Tok::LBrace)) {
        if (!at(Tok::RBrace)) {
          bool more = true;
          while (more && error_.ok()) {
            const std::string field = expect(Tok::Id).text;
            NodeId sub = 0;
            if (accept(Tok::Assign)) {
              if (at(Tok::Id) && peek().text == "_") {
                take();
                sub = leaf(Tag::PWildcard, "");
              } else {
                sub = pattern(true);
                // Preserve the established AST for simple bindings.
                if (arena_[sub].tag == Tag::PBind) {
                  sub = leaf(Tag::Name, arena_[sub].text);
                }
              }
            } else {
              sub = leaf(Tag::Name, field);
            }
            pattern_fields.push_back(node(Tag::PatternField, field, {sub}));
            more = accept(Tok::Comma);
          }
        }
        expect(Tok::RBrace);
      }
      return node(Tag::PConstructor, name, {list(pattern_fields)});
    }
    fail(std::string("Expected pattern, found ") + token_name(peek().kind));
    return 0;
  }

  NodeId constructor() {
    const std::string name = expect(Tok::Id).text;
    NodeId fields_node = list({});
    if (at(Tok::LBrace)) { fields_node = fields(true); }
    return node(Tag::Constructor, name, {fields_node});
  }

  NodeId type_decl() {
    const std::string name = expect(Tok::Id).text;
    const NodeId params_node = generic_params();
    expect(Tok::Assign);
    const NodeId target = typ();
    if (at(Tok::LBrace)) {
      fail("Use data to declare data constructors; type only defines aliases");
    }
    return node(Tag::STypeAlias, name, {params_node, target});
  }

  NodeId data_decl(bool enumeration) {
    take();
    const std::string name = expect(Tok::Id).text;
    if (enumeration && at(Tok::LBracket)) {
      fail("enum does not accept generic parameters");
      return 0;
    }
    const NodeId params_node = generic_params();
    if (enumeration && !arena_[params_node].children.empty()) {
      fail("enum does not accept generic parameters");
      return 0;
    }
    expect(Tok::Assign);
    std::vector<NodeId> constructors;
    bool more = true;
    while (more && error_.ok()) {
      if (enumeration) {
        const std::string case_name = expect(Tok::Id).text;
        if (at(Tok::LBrace)) {
          fail("enum cases cannot declare fields; use data for payloads");
          return 0;
        }
        constructors.push_back(
            node(Tag::Constructor, case_name, {list({})}));
      } else {
        constructors.push_back(constructor());
      }
      more = accept(Tok::Pipe);
    }
    return node(enumeration ? Tag::SEnumDef : Tag::SVariantDef, name,
                {params_node, list(constructors)});
  }

  NodeId tuple_binding() {
    expect(Tok::LParen);
    std::vector<NodeId> items;
    if (at(Tok::RParen)) {
      fail("Tuple binding requires at least one element");
      return 0;
    }
    auto item = [&]() -> NodeId {
      const Token token = expect(Tok::Id);
      if (token.text == "_") { return leaf(Tag::TupleItem, "_"); }
      return leaf(Tag::TupleItem, token.text);
    };
    items.push_back(item());
    const bool comma = accept(Tok::Comma);
    if (!comma) {
      fail("Tuple binding requires a comma");
      return 0;
    }
    bool trailing = at(Tok::RParen);
    while (!at(Tok::RParen) && error_.ok()) {
      items.push_back(item());
      if (!accept(Tok::Comma)) { break; }
      trailing = at(Tok::RParen);
    }
    if (trailing && items.size() > 1) {
      fail("Tuple binding does not accept a trailing comma");
    }
    expect(Tok::RParen);
    expect(Tok::Assign);
    const NodeId value = expression(0);
    return node(Tag::STupleBinding, "",
                {leaf(Tag::Immutable, ""), list(items), some(value)});
  }

  NodeId device_def() {
    SpanGuard span_guard(this);
    expect(Tok::At);
    const Token annotation_name = expect(Tok::Id);
    if (annotation_name.text != "target") {
      fail("Expected target annotation");
      return 0;
    }

    expect(Tok::Assign);
    const Token target_name = expect(Tok::Id);
    expect(Tok::Def);
    const std::string name = expect(Tok::Id).text;
    const NodeId parameters = params();
    const NodeId result = annotation();
    const NodeId body = block();
    return node(Tag::SDeviceDef, name,
                {leaf(Tag::Name, target_name.text), parameters, result, body});
  }

  NodeId simple() {
    SpanGuard span_guard(this);
    if (!error_.ok()) { return 0; }
    if (at(Tok::Data) && ahead(Tok::Id)) { return data_decl(false); }
    if (at(Tok::Enum) && ahead(Tok::Id)) { return data_decl(true); }
    if (accept(Tok::Type)) { return type_decl(); }
    if (accept(Tok::Print)) {
      expect(Tok::LParen);
      const NodeId value = expression(0);
      expect(Tok::RParen);
      return node(Tag::SPrint, "", {value});
    }
    if (accept(Tok::Return)) {
      return node(Tag::SReturn, "", {expression(0)});
    }
    if (accept(Tok::Break)) { return leaf(Tag::SBreak, ""); }
    if (accept(Tok::Continue)) { return leaf(Tag::SContinue, ""); }
    if (at(Tok::Var) || at(Tok::Val)) {
      const Token token = take();
      if (token.kind == Tok::Val && at(Tok::LParen)) {
        return tuple_binding();
      }
      if (token.kind == Tok::Var && at(Tok::LParen)) {
        fail("var does not support tuple destructuring");
        return 0;
      }
      NodeId kind = leaf(Tag::Immutable, "");
      if (token.kind == Tok::Var) { kind = leaf(Tag::Mutable, ""); }
      const std::string name = expect(Tok::Id).text;
      const NodeId type = annotation();
      NodeId value = none();
      if (accept(Tok::Assign)) {
        value = some(expression(0));
      } else if (token.kind == Tok::Val ||
                 arena_[type].tag == Tag::None) {
        fail("Variable declaration needs an initializer or an explicit var type");
      }
      return node(Tag::SVar, name, {kind, type, value});
    }
    if (accept(Tok::Extern)) {
      expect(Tok::Def);
      const std::string name = expect(Tok::Id).text;
      const NodeId generic = generic_params();
      const NodeId parameters = params();
      expect(Tok::Colon);
      const NodeId result = typ();
      if (!arena_[generic].children.empty()) {
        return node(Tag::SGenericDef, name,
                    {generic, parameters, some(result),
                     leaf(Tag::ExternBody, name)});
      }
      return node(Tag::SExternDef, name, {parameters, result});
    }
    const NodeId target = expression(0);
    if (at(Tok::Assign) || at(Tok::PlusAssign)) {
      const Tok op = take().kind;
      const NodeId value = expression(0);
      const Node& lhs = arena_[target];
      if (lhs.tag == Tag::EVar && !is_builtin_type_text(lhs.text) &&
          lhs.text != "Array") {
        if (op == Tok::PlusAssign) {
          return node(Tag::SCompoundAssign, "Add", {target, value});
        }
        return node(Tag::SAssign, lhs.text, {value});
      }
      if (lhs.tag == Tag::EFieldAccess) {
        if (op == Tok::PlusAssign) {
          return node(Tag::SCompoundAssign, "Add", {target, value});
        }
        return node(Tag::SFieldAssign, lhs.text, {lhs.children[0], value});
      }
      if (lhs.tag == Tag::ESubscript) {
        const std::vector<NodeId>& indices =
            arena_[lhs.children[1]].children;
        if (indices.empty()) {
          if (op != Tok::Assign) {
            fail("Invalid assignment target");
            return 0;
          }
          return node(Tag::SSubscriptAssign, "",
                      {lhs.children[0], lhs.children[1], value});
        }
        if (indices.size() == 1) {
          if (op == Tok::PlusAssign) {
            return node(Tag::SCompoundAssign, "Add", {target, value});
          }
          return node(Tag::SSubscriptAssign, "",
                      {lhs.children[0], indices[0], value});
        }
      }
      fail("Invalid assignment target");
      return 0;
    }
    return node(Tag::SExpr, "", {target});
  }

  NodeId block() {
    SpanGuard span_guard(this);
    expect(Tok::LBrace);
    std::vector<NodeId> values;
    while (!at(Tok::RBrace) && error_.ok()) {
      values.push_back(statement());
    }
    expect(Tok::RBrace);
    return list(values);
  }

  NodeId methods(bool signature) {
    SpanGuard span_guard(this);
    expect(Tok::LBrace);
    std::vector<NodeId> values;
    while (!at(Tok::RBrace) && error_.ok()) {
      SpanGuard method_span(this);
      std::string name;
      if (accept(Tok::Operator)) {
        name = operator_name(take().kind);
        if (name.empty()) { fail("Expected overloadable operator"); }
      } else {
        expect(Tok::Def);
        name = expect(Tok::Id).text;
      }
      const NodeId parameters = params();
      const NodeId result = annotation();
      if (signature) {
        expect(Tok::Semicolon);
        values.push_back(
            node(Tag::MethodSig, name, {parameters, result}));
      } else {
        values.push_back(
            node(Tag::Method, name, {parameters, result, block()}));
      }
    }
    expect(Tok::RBrace);
    return list(values);
  }

  NodeId implement_args() {
    std::vector<NodeId> values;
    if (accept(Tok::LBracket)) {
      if (!at(Tok::RBracket)) {
        bool more = true;
        while (more && error_.ok()) {
          if (at(Tok::Id) && !ahead(Tok::Dot) && !ahead(Tok::LBracket) &&
              !ahead(Tok::Ellipsis)) {
            const std::string name = take().text;
            Tag tag = Tag::TypeParam;
            if (accept(Tok::Colon)) {
              expect(Tok::TInt);
              tag = Tag::IntParam;
              if (accept(Tok::Ellipsis)) { tag = Tag::IntPackParam; }
            }
            values.push_back(leaf(tag, name));
          } else {
            values.push_back(type_arg());
          }
          more = accept(Tok::Comma);
        }
      }
      expect(Tok::RBracket);
    }
    return list(values);
  }

  NodeId statement() {
    SpanGuard span_guard(this);
    if (!error_.ok()) { return 0; }
    if (at(Tok::At)) { return device_def(); }
    if (accept(Tok::Module)) {
      const NodeId module_path = path();
      expect(Tok::Semicolon);
      return node(Tag::SModuleDecl, "", {module_path});
    }
    if (accept(Tok::Import)) {
      const NodeId import_path = path();
      NodeId alias = none();
      if (accept(Tok::As)) {
        alias = some(leaf(Tag::Name, expect(Tok::Id).text));
      }
      expect(Tok::Semicolon);
      return node(Tag::SImport, "",
                  {node(Tag::ImportModule, "", {import_path, alias})});
    }
    if (accept(Tok::From)) {
      const NodeId import_path = path();
      expect(Tok::Import);
      std::vector<NodeId> names;
      bool more = true;
      while (more && error_.ok()) {
        const std::string name = expect(Tok::Id).text;
        NodeId alias = none();
        if (accept(Tok::As)) {
          alias = some(leaf(Tag::Name, expect(Tok::Id).text));
        }
        names.push_back(node(Tag::ImportName, name, {alias}));
        more = accept(Tok::Comma);
      }
      expect(Tok::Semicolon);
      return node(Tag::SImport, "",
                  {node(Tag::ImportNames, "", {import_path, list(names)})});
    }
    if (accept(Tok::Export)) {
      const Tok k = peek().kind;
      if (k != Tok::Data && k != Tok::Enum && k != Tok::Extern &&
          k != Tok::Type && k != Tok::Trait && k != Tok::Record &&
          k != Tok::Def && k != Tok::Var && k != Tok::Val) {
        fail("Expected exportable declaration");
        return 0;
      }
      return node(Tag::SExport, "", {statement()});
    }
    if (accept(Tok::Record)) {
      const std::string name = expect(Tok::Id).text;
      const NodeId generic = generic_params();
      return node(Tag::SRecordDef, name, {generic, fields(false)});
    }
    if (accept(Tok::Trait)) {
      const std::string name = expect(Tok::Id).text;
      const NodeId generic = generic_params();
      return node(Tag::STraitDef, name, {generic, methods(true)});
    }
    if (accept(Tok::Implement)) {
      const std::string name = expect(Tok::Id).text;
      const NodeId args = implement_args();
      const std::vector<NodeId>& raw = arena_[args].children;
      if (accept(Tok::For)) {
        const std::string record_name = expect(Tok::Id).text;
        const NodeId record_params = generic_params();
        std::vector<NodeId> converted;
        for (const NodeId arg_id : raw) {
          const Node& arg = arena_[arg_id];
          NodeId value = arg_id;
          if (arg.tag == Tag::TypeParam) {
            value = node(Tag::TypeArg, "",
                         {leaf(Tag::TNamedType, arg.text)});
          }
          if (arg.tag == Tag::IntParam || arg.tag == Tag::IntPackParam) {
            const Tag tag = arg.tag == Tag::IntPackParam ? Tag::ConstPack
                                                         : Tag::ConstName;
            value = node(Tag::ConstArg, "", {leaf(tag, arg.text)});
          }
          converted.push_back(value);
        }
        return node(Tag::STraitImplementDef, name,
                    {list(converted), leaf(Tag::Name, record_name),
                     record_params, methods(false)});
      }
      for (const NodeId arg_id : raw) {
        const Tag tag = arena_[arg_id].tag;
        if (tag != Tag::TypeParam && tag != Tag::IntParam &&
            tag != Tag::IntPackParam) {
          fail("Implementation type parameters must be parameter names");
        }
      }
      return node(Tag::SImplementDef, name, {args, methods(false)});
    }
    if (accept(Tok::Def)) {
      const std::string name = expect(Tok::Id).text;
      const NodeId generic = generic_params();
      const NodeId parameters = params();
      const NodeId result = annotation();
      const NodeId body = block();
      if (arena_[generic].children.empty()) {
        return node(Tag::SDef, name, {parameters, result, body});
      }
      return node(Tag::SGenericDef, name,
                  {generic, parameters, result, body});
    }
    if (accept(Tok::If)) {
      expect(Tok::LParen);
      const NodeId condition = expression(0);
      expect(Tok::RParen);
      const NodeId yes = block();
      NodeId no = none();
      if (accept(Tok::Else)) { no = some(block()); }
      return node(Tag::SIf, "", {condition, yes, no});
    }
    if (accept(Tok::While)) {
      expect(Tok::LParen);
      const NodeId condition = expression(0);
      expect(Tok::RParen);
      return node(Tag::SWhile, "", {condition, block()});
    }
    if (accept(Tok::For)) {
      expect(Tok::LParen);
      const std::string name = expect(Tok::Id).text;
      expect(Tok::In);
      const NodeId start = range_expression();
      NodeId iterable = node(Tag::ForIterableExpr, "", {start});
      if (accept(Tok::Colon)) {
        const NodeId stop = range_expression();
        NodeId step = none();
        if (accept(Tok::Colon)) { step = some(range_expression()); }
        iterable = node(Tag::ForRange, "", {start, stop, step});
      }
      expect(Tok::RParen);
      return node(Tag::SFor, name, {iterable, block()});
    }
    if (accept(Tok::Match)) {
      const NodeId value = expression(0);
      expect(Tok::LBrace);
      std::vector<NodeId> cases;
      while (at(Tok::Case) && error_.ok()) {
        SpanGuard case_span(this);
        take();
        const NodeId pattern_node = pattern(false);
        expect(Tok::FatArrow);
        NodeId body = 0;
        if (at(Tok::LBrace)) {
          body = block();
        } else {
          const NodeId statement_node = simple();
          expect(Tok::Semicolon);
          body = node(Tag::List, "", {statement_node});
        }
        cases.push_back(node(Tag::MatchCase, "", {pattern_node, body}));
      }
      if (cases.empty()) { fail("Expected at least one match case"); }
      expect(Tok::RBrace);
      return node(Tag::SMatch, "", {value, list(cases)});
    }
    const NodeId statement_node = simple();
    expect(Tok::Semicolon);
    return statement_node;
  }

  NodeId range_expression() { return expression(0); }

  std::vector<Token> tokens_;
  std::size_t position_ = 0;
  Arena& arena_;
  ParseError error_;
  SourceSpan span_start_;
  SourceSpan last_span_;
  bool span_active_ = false;
};

std::string node_json(const Arena& arena, NodeId id) {
  const Node& node = arena[id];
  std::string out = "[" + escape_text(tag_name(node.tag)) + "," +
                    escape_text(node.text) + ",[";
  for (std::size_t i = 0; i < node.children.size(); ++i) {
    if (i > 0) { out += ","; }
    out += node_json(arena, node.children[i]);
  }
  out += "]]";
  return out;
}

}  // namespace

ParseResult parse(std::string_view source, std::string_view source_name) {
  LexResult lexed = lex(source);
  ParseResult result;
  ParserImpl parser(std::move(lexed.tokens), lexed.error, result.arena);
  result.root = parser.program();
  result.error = parser.take_error();
  result.error.diagnostic.source = std::string(source_name);
  for (auto& node : result.arena.nodes()) node.span.source = std::string(source_name);
  return result;
}

std::string to_json(const ParseResult& result) {
  if (!result.error.ok()) {
    return "{\"error\":" + escape_text(result.error.message) +
           ",\"line\":" + std::to_string(result.error.line) +
           ",\"column\":" + std::to_string(result.error.column) +
           diagnostic_json(result.error.diagnostic) + "}";
  }
  return node_json(result.arena, result.root);
}

}  // namespace mulang_frontend
