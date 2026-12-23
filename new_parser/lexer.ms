module new_parser.lexer;

import std.string as str;

export record Token {
    kind : String,
    text : String,
    offset : Int,
    line : Int,
    column : Int
}

export record Lexer {
    source : String,
    var offset : Int,
    var line : Int,
    var column : Int,
    var error : String,
    var error_line : Int,
    var error_column : Int
}

def digit(c : Int) : Bool { return 48 <= c and c <= 57; }
def digit_value(c : Int) : Int {
    if (digit(c)) { return c - 48; }
    if (97 <= c and c <= 102) { return c - 97 + 10; }
    if (65 <= c and c <= 70) { return c - 65 + 10; }
    return -1;
}
def letter(c : Int) : Bool {
    return (65 <= c and c <= 90) or (97 <= c and c <= 122) or c == 95;
}

def keyword(s : String) : Bool {
    return s == "var" or s == "val" or s == "def" or s == "extern"
        or s == "module" or s == "import" or s == "export" or s == "from"
        or s == "as" or s == "type" or s == "data" or s == "enum" or s == "record" or s == "trait"
        or s == "implement" or s == "operator" or s == "for" or s == "in"
        or s == "new" or s == "return" or s == "break" or s == "continue"
        or s == "match" or s == "case" or s == "and" or s == "or" or s == "not"
        or s == "Int" or s == "Float" or s == "Double" or s == "Bool"
        or s == "String" or s == "Unit" or s == "Array" or s == "true"
        or s == "false" or s == "unit" or s == "while" or s == "if"
        or s == "else" or s == "print";
}

implement Lexer {
    def byte(self : Self, ahead : Int) : Int {
        if (self.offset + ahead >= str.length(self.source)) { return -1; }
        return str.byte_at(self.source, self.offset + ahead);
    }

    def take(var self : Self) : Unit {
        if (self.byte(0) == 10) {
            self.line += 1;
            self.column = 1;
        } else { self.column += 1; }
        self.offset += 1;
    }

    def fail(var self : Self, message : String) : Unit {
        if (self.error == "") {
            self.error = message;
            self.error_line = self.line;
            self.error_column = self.column;
        }
        self.offset = str.length(self.source);
    }

    def skip(var self : Self) : Unit {
        var scanning = true;
        while (scanning and self.error == "") {
            val c = self.byte(0);
            if (c == 32 or c == 9 or c == 10 or c == 13) {
                self.take();
            } else {
                if (c == 35) {
                    while (self.byte(0) != -1 and self.byte(0) != 10 and self.byte(0) != 13) {
                        self.take();
                    }
                } else {
                    if (c == 40 and self.byte(1) == 42) {
                        self.take(); self.take();
                        while (self.byte(0) != -1 and not (self.byte(0) == 42 and self.byte(1) == 41)) {
                            self.take();
                        }
                        if (self.byte(0) == -1) { self.fail("Unclosed comment"); }
                        else { self.take(); self.take(); }
                    } else { scanning = false; }
                }
            }
        }
    }

    def next(var self : Self) : Token {
        self.skip();
        val start = self.offset;
        val line = self.line;
        val column = self.column;
        val c = self.byte(0);
        if (c == -1) { return Token("EOF", "", start, line, column); }
        if (letter(c)) {
            self.take();
            while (letter(self.byte(0)) or digit(self.byte(0))) { self.take(); }
            val text = str.substring(self.source, start, self.offset - start);
            if (keyword(text)) { return Token(text, text, start, line, column); }
            return Token("ID", text, start, line, column);
        }
        if (digit(c)) {
            var base = 10; var prefixed = false;
            if (c == 48 and (self.byte(1) == 120 or self.byte(1) == 88 or self.byte(1) == 98 or self.byte(1) == 66)) {
                base = 16;
                if (self.byte(1) == 98 or self.byte(1) == 66) { base = 2; }
                prefixed = true; self.take(); self.take();
            }
            var integer = 0; var overflow = false; var digits = 0;
            var separated = false; var last_separator = false; var scanning = true;
            while (scanning and self.error == "") {
                val d = digit_value(self.byte(0));
                if (d >= 0 and d < base) {
                # Integer literals retain the established signed 63-bit range.
                    if (integer > (4611686018427387903 - d) / base) { overflow = true; }
                    else { integer = integer * base + d; }
                    digits += 1; last_separator = false; self.take();
                } else {
                    if (self.byte(0) == 95) {
                        if (digits == 0) { self.fail("Integer separator must follow a digit"); }
                        else { separated = true; last_separator = true; self.take(); }
                    } else { scanning = false; }
                }
            }
            if (self.error == "" and (digits == 0 or last_separator)) { self.fail("Integer literal must end with a digit"); }
            var kind = "INT";
            if (not prefixed and self.byte(0) == 46 and digit(self.byte(1))) {
                kind = "DOUBLE";
                self.take();
                while (digit(self.byte(0))) { self.take(); }
                # Consume an exponent only when it is complete (longest lexical match).
                if (self.byte(0) == 101 or self.byte(0) == 69) {
                    var ahead = 1;
                    if (self.byte(ahead) == 43 or self.byte(ahead) == 45) { ahead += 1; }
                    if (digit(self.byte(ahead))) {
                        self.take();
                        if (self.byte(0) == 43 or self.byte(0) == 45) { self.take(); }
                        while (digit(self.byte(0))) { self.take(); }
                    }
                }
                if (self.byte(0) == 102 or self.byte(0) == 70) {
                    kind = "FLOAT"; self.take();
                } else {
                    if (self.byte(0) == 100 or self.byte(0) == 68) { self.take(); }
                }
            }
            var text = str.substring(self.source, start, self.offset - start);
            if (self.error == "" and (letter(self.byte(0)) or digit(self.byte(0)))) { self.fail("Invalid numeric literal"); }
            if (self.error == "" and kind != "INT" and separated) { self.fail("Digit separators are only supported in Int literals"); }
            if (kind == "INT" and overflow) { self.fail("Integer literal out of range"); }
            # Canonical decimal spelling also serves const generic arguments
            # and the existing bytecode encoder; ordinary literals retain text.
            if (kind == "INT" and (prefixed or separated)) { text = "%d" % (integer,); }
            return Token(kind, text, start, line, column);
        }
        if (c == 34) {
            if (self.byte(1) == 34 and self.byte(2) == 34) {
                self.take(); self.take(); self.take(); val content = self.offset;
                while (self.byte(0) != -1 and not (self.byte(0) == 34 and self.byte(1) == 34 and self.byte(2) == 34)) { self.take(); }
                val text = str.substring(self.source,content,self.offset-content);
                if (self.byte(0) == -1) {
                    self.fail("Unterminated raw string literal"); self.error_line = line; self.error_column = column;
                } else { self.take(); self.take(); self.take(); }
                return Token("STRING",text,start,line,column);
            }
            self.take();
            var text = "";
            while (self.byte(0) != 34 and self.error == "") {
                val ch = self.byte(0);
                if (ch == -1 or ch == 10 or ch == 13) {
                    self.fail("Unterminated string literal");
                } else {
                    if (ch == 92) {
                        self.take();
                        val escaped = self.byte(0);
                        if (escaped == 34) { text = text + "\""; }
                        else {
                            if (escaped == 92) { text = text + "\\"; }
                            else {
                                if (escaped == 110) { text = text + "\n"; }
                                else {
                                    if (escaped == 114) { text = text + "\r"; }
                                    else {
                                        if (escaped == 116) { text = text + "\t"; }
                                        else { self.fail("Unknown string escape"); }
                                    }
                                }
                            }
                        }
                        if (self.error == "") { self.take(); }
                    } else {
                        text = text + str.substring(self.source, self.offset, 1);
                        self.take();
                    }
                }
            }
            if (self.error == "") { self.take(); }
            return Token("STRING", text, start, line, column);
        }
        val two = str.substring(self.source, start, 2);
        if (str.substring(self.source, start, 3) == "...") {
            self.take(); self.take(); self.take();
            return Token("...", "...", start, line, column);
        }
        if (two == "==" or two == "!=" or two == "<=" or two == ">=" or two == "+="
            or two == "=>" or two == "->" or two == "|>" or two == ">>" or two == "<<") {
            self.take(); self.take();
            return Token(two, two, start, line, column);
        }
        val one = str.substring(self.source, start, 1);
        if (str.index_of_from("=$:,.|<>&^~+-*/%{}[]();", one, 0) >= 0) {
            self.take();
            return Token(one, one, start, line, column);
        }
        self.fail("Unexpected character: " + one);
        return Token("EOF", "", start, line, column);
    }
}

export def lexer(source : String) : Lexer {
    return Lexer(source, 0, 1, 1, "", 0, 0);
}
