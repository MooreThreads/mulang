// Byte-oriented lexer matching new_parser/lexer.ms.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mulang_frontend {

enum class Tok : std::uint8_t {
  Eof,
  Id,
  Int,
  Float,
  Double,
  String,

  // Keywords.
  Var,
  Val,
  Def,
  Extern,
  Module,
  Import,
  Export,
  From,
  As,
  Type,
  Data,
  Enum,
  Record,
  Trait,
  Implement,
  Operator,
  For,
  In,
  New,
  Return,
  Break,
  Continue,
  Match,
  Case,
  And,
  Or,
  Not,
  While,
  If,
  Else,
  Print,
  TInt,
  TFloat,
  TDouble,
  TBool,
  TString,
  TUnit,
  Array,
  True,
  False,
  Unit,

  // Punctuation and operators.
  At,
  LParen,
  RParen,
  LBrace,
  RBrace,
  LBracket,
  RBracket,
  Semicolon,
  Comma,
  Dot,
  Colon,
  Assign,
  Dollar,
  Pipe,
  Amp,
  Caret,
  Tilde,
  Plus,
  Minus,
  Star,
  Slash,
  Percent,
  Lt,
  Gt,
  EqEq,
  NotEq,
  Le,
  Ge,
  PlusAssign,
  Arrow,
  FatArrow,
  PipeGreater,
  Shr,
  Shl,
  Ellipsis,
};

const char* token_name(Tok kind) noexcept;
bool is_contextual_declaration_keyword(Tok kind) noexcept;

struct Token {
  Tok kind = Tok::Eof;
  std::string text;
  int offset = 0;
  int line = 1;
  int column = 1;
  // Exclusive source end, independent of decoded/normalized token text.
  int end_offset = 0;
  int end_line = 1;
  int end_column = 1;
};

struct LexError {
  std::string message;
  int line = 1;
  int column = 1;

  bool ok() const noexcept { return message.empty(); }
};

struct LexResult {
  std::vector<Token> tokens;
  LexError error;
};

LexResult lex(std::string_view source);

}  // namespace mulang_frontend
