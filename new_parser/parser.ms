module new_parser.parser;

import std.string as str;
import new_parser.lexer as lex;
from new_parser.lexer import Token;
import new_parser.ast as ast;
from new_parser.ast import Node, Nodes;

export record ParseResult {
    var nodes : Array[Node],
    root : Int,
    error : String,
    line : Int,
    column : Int
}

record Parser {
    tokens : Array[Token],
    token_count : Int,
    var position : Int,
    var arena : Array[Node],
    var node_count : Int,
    var error : String,
    var error_line : Int,
    var error_column : Int
}

def precedence(op : String) : Int {
    if (op == "|>") { return 1; }
    if (op == "or") { return 2; }
    if (op == "and") { return 3; }
    if (op == "<" or op == "<=" or op == ">" or op == ">=" or op == "==" or op == "!=") { return 5; }
    if (op == "|") { return 6; }
    if (op == "^") { return 7; }
    if (op == "&") { return 8; }
    if (op == "<<" or op == ">>") { return 9; }
    if (op == "+" or op == "-") { return 10; }
    if (op == "*" or op == "/" or op == "%") { return 11; }
    return 0;
}

def binop(op : String) : String {
    if (op == "+") { return "Add"; }
    if (op == "-") { return "Sub"; }
    if (op == "*") { return "Mul"; }
    if (op == "/") { return "Div"; }
    if (op == "%") { return "Mod"; }
    if (op == "&") { return "BitAnd"; }
    if (op == "|") { return "BitOr"; }
    if (op == "^") { return "BitXor"; }
    if (op == "<<") { return "Shl"; }
    if (op == ">>") { return "GtGt"; }
    if (op == "|>") { return "Pipe"; }
    if (op == "and") { return "And"; }
    if (op == "or") { return "Or"; }
    if (op == "<") { return "Lt"; }
    if (op == "<=") { return "Le"; }
    if (op == ">") { return "Gt"; }
    if (op == ">=") { return "Ge"; }
    if (op == "==") { return "Eq"; }
    return "Ne";
}

def builtin_type(name : String) : String {
    if (name == "Int") { return "TIntType"; }
    if (name == "Float") { return "TFloatType"; }
    if (name == "Double") { return "TDoubleType"; }
    if (name == "Bool") { return "TBoolType"; }
    if (name == "String") { return "TStringType"; }
    if (name == "Unit") { return "TUnitType"; }
    return "";
}

def operator_name(op : String) : String {
    if (op == "+") { return "__add__"; }
    if (op == "-") { return "__sub__"; }
    if (op == "*") { return "__mul__"; }
    if (op == "/") { return "__div__"; }
    if (op == "%") { return "__mod__"; }
    if (op == "&") { return "__and__"; }
    if (op == "|") { return "__or__"; }
    if (op == "^") { return "__xor__"; }
    if (op == "<<") { return "__lshift__"; }
    if (op == ">>") { return "__rshift__"; }
    if (op == "~") { return "__invert__"; }
    if (op == "<") { return "__lt__"; }
    if (op == "<=") { return "__le__"; }
    if (op == ">") { return "__gt__"; }
    if (op == ">=") { return "__ge__"; }
    if (op == "==") { return "__eq__"; }
    if (op == "!=") { return "__ne__"; }
    return "";
}

implement Parser {
    def peek(self : Self) : Token { return self.tokens[self.position]; }
    def at(self : Self, kind : String) : Bool {
        val actual = self.peek().kind;
        # Contextual declaration keywords remain valid field/parameter names.
        return actual == kind or (kind == "ID" and (actual == "data" or actual == "enum" or actual == "record"));
    }
    def ahead(self : Self, kind : String) : Bool {
        if (self.position + 1 >= self.token_count) { return false; }
        return self.tokens[self.position + 1].kind == kind;
    }
    def take(var self : Self) : Token {
        val token = self.peek();
        if (self.position + 1 < self.token_count) { self.position += 1; }
        return token;
    }
    def accept(var self : Self, kind : String) : Bool {
        if (self.at(kind) and self.error == "") { self.take(); return true; }
        return false;
    }
    def fail(var self : Self, message : String) : Unit {
        if (self.error == "") {
            self.error = message;
            self.error_line = self.peek().line;
            self.error_column = self.peek().column;
        }
        self.position = self.token_count - 1;
    }
    def expect(var self : Self, kind : String) : Token {
        val token = self.peek();
        if (not self.accept(kind)) {
            self.fail("Expected " + kind + ", found " + token.kind);
        }
        return token;
    }
    def node(var self : Self, tag : String, text : String, children : Array[Int]) : Int {
        if (self.node_count == self.arena.length()) {
            val grown = new Array[Node](self.node_count * 2, Node("", "", new Array[Int](0)));
            for (i in 0:self.node_count) { grown[i] = self.arena[i]; }
            self.arena = grown;
        }
        val index = self.node_count;
        self.arena[index] = Node(tag, text, children);
        self.node_count += 1;
        return index;
    }
    def leaf(var self : Self, tag : String, text : String) : Int {
        return self.node(tag, text, new Array[Int](0));
    }
    def list(var self : Self, values : Nodes) : Int {
        return self.node("List", "", values.array());
    }
    def none(var self : Self) : Int { return self.leaf("None", ""); }
    def some(var self : Self, value : Int) : Int { return self.node("Some", "", [value]); }
    def kind(var self : Self) : Int {
        if (self.accept("var")) { return self.leaf("Mutable", ""); }
        return self.leaf("Immutable", "");
    }
    def path(var self : Self) : Int {
        val parts = ast.nodes();
        parts.push(self.leaf("Name", self.expect("ID").text));
        while (self.accept(".")) { parts.push(self.leaf("Name", self.expect("ID").text)); }
        return self.list(parts);
    }
    def generic_params(var self : Self) : Int {
        val values = ast.nodes();
        if (self.accept("[")) {
            if (not self.at("]")) {
                var more = true;
                while (more and self.error == "") {
                    val name = self.expect("ID").text;
                    var tag = "TypeParam";
                    val bounds = ast.nodes();
                    if (self.accept(":")) {
                        if (self.at("Int") and not self.ahead("|")) {
                            self.take();
                            tag = "IntParam";
                            if (self.accept("...")) { tag = "IntPackParam"; }
                        } else { bounds.push(self.typ()); }
                    }
                    values.push(self.node(tag, name, bounds.array()));
                    more = self.accept(",");
                }
            }
            self.expect("]");
        }
        return self.list(values);
    }
    def type_arg(var self : Self) : Int {
        if (self.at("INT") or self.at("-")) {
            var sign = "";
            if (self.accept("-")) { sign = "-"; }
            val value = self.leaf("ConstInt", sign + self.expect("INT").text);
            return self.node("ConstArg", "", [value]);
        }
        if (self.at("ID") and self.ahead("...")) {
            val name = self.take().text; self.take();
            return self.node("ConstArg", "", [self.leaf("ConstPack", name)]);
        }
        # Bare names in generic argument position use the legacy ConstName AST tag.
        if (self.at("ID") and not self.ahead(".") and not self.ahead("[") and not self.ahead("|") and not self.ahead("->")) {
            return self.node("ConstArg", "", [self.leaf("ConstName", self.take().text)]);
        }
        return self.node("TypeArg", "", [self.typ()]);
    }
    def type_args(var self : Self) : Int {
        val values = ast.nodes();
        self.expect("[");
        if (not self.at("]")) {
            var more = true;
            while (more and self.error == "") {
                values.push(self.type_arg()); more = self.accept(",");
            }
        }
        self.expect("]");
        return self.list(values);
    }
    def atomic_type(var self : Self) : Int {
        if (self.error != "") { return 0; }
        val builtin = builtin_type(self.peek().kind);
        if (builtin != "") { self.take(); return self.leaf(builtin, ""); }
        if (self.accept("Array")) {
            self.expect("["); val item = self.typ(); self.expect("]");
            return self.node("TArrayType", "", [item]);
        }
        if (self.accept("(")) {
            val item = self.typ(); self.expect(")"); return item;
        }
        if (self.at("ID")) {
            val path = self.path();
            val parts = self.arena[path].children;
            val name = self.arena[parts[0]].text;
            if (self.at("[")) {
                val args = self.type_args();
                if (parts.length() > 1) { return self.node("TQualifiedAppliedType", "", [path, args]); }
                if (name == "Tuple") {
                    val values = ast.nodes();
                    val children = self.arena[args].children;
                    for (i in 0:children.length()) {
                        val arg = self.arena[children[i]];
                        if (arg.tag != "TypeArg") { self.fail("Tuple type arguments must be types"); }
                        values.push(arg.children[0]);
                    }
                    return self.node("TTupleType", "", [self.list(values)]);
                }
                return self.node("TAppliedType", name, [args]);
            }
            if (parts.length() > 1) { return self.node("TQualifiedType", "", [path]); }
            return self.leaf("TNamedType", name);
        }
        self.fail("Expected type, found " + self.peek().kind); return 0;
    }
    def typ(var self : Self) : Int {
        var left = self.atomic_type();
        if (self.at("|")) {
            val members = ast.nodes(); members.push(left);
            while (self.accept("|")) { members.push(self.atomic_type()); }
            left = self.node("TUnionType", "", members.array());
        }
        if (self.accept("->")) { return self.node("TFuncType", "", [left, self.typ()]); }
        return left;
    }
    def annotation(var self : Self) : Int {
        if (self.accept(":")) { return self.some(self.typ()); }
        return self.none();
    }
    def fields(var self : Self, variant : Bool) : Int {
        val values = ast.nodes();
        self.expect("{");
        if (not self.at("}")) {
            var more = true;
            while (more and self.error == "") {
                var kind = self.leaf("Immutable", "");
                if (not variant) { kind = self.kind(); }
                val name = self.expect("ID").text;
                self.expect(":");
                values.push(self.node("Field", name, [kind, self.typ()]));
                more = self.accept(",");
            }
        }
        self.expect("}"); return self.list(values);
    }
    def params(var self : Self) : Int {
        val values = ast.nodes();
        self.expect("(");
        if (not self.at(")")) {
            var more = true;
            while (more and self.error == "") {
                val kind = self.kind();
                val name = self.expect("ID").text;
                self.expect(":");
                values.push(self.node("Param", name, [kind, self.typ()]));
                more = self.accept(",");
            }
        }
        self.expect(")"); return self.list(values);
    }
    def expressions(var self : Self, close : String, nonempty : Bool, trailing : Bool) : Int {
        val values = ast.nodes();
        if (nonempty or not self.at(close)) {
            var more = true;
            while (more and self.error == "") {
                values.push(self.expression(0)); more = self.accept(",");
                if (trailing and self.at(close)) { more = false; }
            }
        }
        self.expect(close); return self.list(values);
    }
    def primary(var self : Self) : Int {
        if (self.error != "") { return 0; }
        val token = self.take();
        val kind = token.kind;
        if (kind == "INT") { return self.leaf("EInt", token.text); }
        if (kind == "FLOAT") { return self.leaf("EFloat", token.text); }
        if (kind == "DOUBLE") { return self.leaf("EDouble", token.text); }
        if (kind == "STRING") { return self.leaf("EString", token.text); }
        if (kind == "true" or kind == "false") { return self.leaf("EBool", token.text); }
        if (kind == "unit") { return self.leaf("EUnit", ""); }
        if (kind == "ID" or kind == "data" or kind == "enum" or kind == "record" or builtin_type(kind) != "" or kind == "Array") {
            return self.leaf("EVar", token.text);
        }
        if (kind == "[") { return self.node("EArrayLiteral", "", [self.expressions("]", true, true)]); }
        if (kind == "(") {
            val first = self.expression(0);
            if (self.accept(",")) {
                val items = ast.nodes(); items.push(first);
                if (not self.at(")")) {
                    var more = true;
                    while (more and self.error == "") {
                        items.push(self.expression(0)); more = self.accept(",");
                        if (self.at(")")) { more = false; }
                    }
                }
                self.expect(")"); return self.node("ETupleLiteral", "", [self.list(items)]);
            }
            self.expect(")"); return first;
        }
        if (kind == "new") {
            self.expect("Array"); self.expect("[");
            val item = self.typ(); self.expect("]"); self.expect("(");
            val size = self.expression(0);
            var init = self.none();
            if (self.accept(",")) { init = self.some(self.expression(0)); }
            self.expect(")"); return self.node("ENewArray", "", [item, size, init]);
        }
        if (self.error == "") {
            self.fail("Expected expression, found " + kind);
            self.error_line = token.line;
            self.error_column = token.column;
        }
        return 0;
    }
    def expression(var self : Self, minimum : Int) : Int {
        if (self.error != "") { return 0; }
        if (self.at("ID") and self.ahead("...")) { val name = self.take().text; self.take(); return self.leaf("EPackArgument", name); }
        if (self.at("$") and minimum == 0) {
            self.take(); val kind = self.kind(); val name = self.expect("ID").text;
            val typ = self.annotation(); self.expect("=>");
            val param = self.node("LambdaParam", name, [kind, typ]);
            return self.node("ELambda", "", [param, self.expression(0)]);
        }
        var left = 0;
        if (self.at("not") and minimum <= 4) {
            self.take(); left = self.node("EUnaryOp", "Not", [self.expression(4)]);
        } else {
            if (self.at("-") or self.at("~")) {
                val op = self.take().kind;
                var name = "Neg";
                if (op == "~") { name = "BitNot"; }
                left = self.node("EUnaryOp", name, [self.expression(12)]);
            } else { left = self.primary(); }
        }
        var scanning = true;
        while (scanning and self.error == "") {
            val op = self.peek().kind;
            if (op == "(" and minimum <= 13) {
                self.take(); val args = ast.nodes();
                if (not self.at(")")) {
                    var more = true;
                    while (more and self.error == "") {
                        if (self.at("ID") and self.ahead("=")) {
                            val name = self.take().text; self.take();
                            args.push(self.node("NamedArg", name, [self.expression(0)]));
                        } else { args.push(self.node("PositionalArg", "", [self.expression(0)])); }
                        more = self.accept(",");
                    }
                }
                self.expect(")"); left = self.node("ECall", "", [left, self.list(args)]);
            } else {
                if (op == "[" and minimum <= 13) {
                    self.take(); left = self.node("ESubscript", "", [left, self.expressions("]", true, false)]);
                } else {
                    if (op == "." and minimum <= 13) {
                        self.take(); left = self.node("EFieldAccess", self.expect("ID").text, [left]);
                    } else {
                        val priority = precedence(op);
                        if (priority > 0 and priority >= minimum) {
                            self.take();
                            left = self.node("EBinOp", binop(op), [left, self.expression(priority + 1)]);
                        } else { scanning = false; }
                    }
                }
            }
        }
        if (minimum == 0 and self.accept("if")) {
            val condition = self.expression(1); self.expect("else");
            # Condition first in the AST matches its evaluation order.
            return self.node("EConditional", "", [condition,left,self.expression(0)]);
        }
        return left;
    }
    def constructor(var self : Self) : Int {
        val name = self.expect("ID").text;
        var fields = self.list(ast.nodes());
        if (self.at("{")) { fields = self.fields(true); }
        return self.node("Constructor", name, [fields]);
    }
    def type_decl(var self : Self) : Int {
        val name = self.expect("ID").text;
        val params = self.generic_params(); self.expect("=");
        val target = self.typ();
        if (self.at("{")) { self.fail("Use data to declare data constructors; type only defines aliases"); }
        return self.node("STypeAlias", name, [params, target]);
    }
    def data_decl(var self : Self, enumeration : Bool) : Int {
        self.take(); val name = self.expect("ID").text;
        if (enumeration and self.at("[")) { self.fail("enum does not accept generic parameters"); return 0; }
        val params = self.generic_params();
        if (enumeration and self.arena[params].children.length() != 0) { self.fail("enum does not accept generic parameters"); return 0; }
        self.expect("="); val ctors = ast.nodes(); var more = true;
        while (more and self.error == "") {
            if (enumeration) {
                val case_name = self.expect("ID").text;
                if (self.at("{")) { self.fail("enum cases cannot declare fields; use data for payloads"); return 0; }
                ctors.push(self.node("Constructor", case_name, [self.list(ast.nodes())]));
            } else { ctors.push(self.constructor()); }
            more = self.accept("|");
        }
        var tag = "SVariantDef"; if (enumeration) { tag = "SEnumDef"; }
        return self.node(tag, name, [params, self.list(ctors)]);
    }
    def simple(var self : Self) : Int {
        if (self.error != "") { return 0; }
        if (self.at("data") and self.ahead("ID")) { return self.data_decl(false); }
        if (self.at("enum") and self.ahead("ID")) { return self.data_decl(true); }
        if (self.accept("type")) { return self.type_decl(); }
        if (self.accept("print")) {
            self.expect("("); val value = self.expression(0); self.expect(")");
            return self.node("SPrint", "", [value]);
        }
        if (self.accept("return")) { return self.node("SReturn", "", [self.expression(0)]); }
        if (self.accept("break")) { return self.leaf("SBreak", ""); }
        if (self.accept("continue")) { return self.leaf("SContinue", ""); }
        if (self.at("var") or self.at("val")) {
            val token = self.take();
            var kind = self.leaf("Immutable", "");
            if (token.kind == "var") { kind = self.leaf("Mutable", ""); }
            val name = self.expect("ID").text; val typ = self.annotation();
            var value = self.none();
            if (self.accept("=")) { value = self.some(self.expression(0)); }
            else {
                if (token.kind == "val" or self.arena[typ].tag == "None") {
                    self.fail("Variable declaration needs an initializer or an explicit var type");
                }
            }
            return self.node("SVar", name, [kind, typ, value]);
        }
        if (self.accept("extern")) {
            self.expect("def"); val name = self.expect("ID").text;
            val generic = self.generic_params();
            val params = self.params(); self.expect(":");
            val result = self.typ();
            if (self.arena[generic].children.length() > 0) {
                return self.node("SGenericDef", name, [generic, params, self.some(result), self.leaf("ExternBody", name)]);
            }
            return self.node("SExternDef", name, [params, result]);
        }
        val target = self.expression(0);
        if (self.at("=") or self.at("+=")) {
            val op = self.take().kind;
            val value = self.expression(0);
            val lhs = self.arena[target];
            if (lhs.tag == "EVar" and builtin_type(lhs.text) == "" and lhs.text != "Array") {
                if (op == "+=") { return self.node("SCompoundAssign", "Add", [target, value]); }
                return self.node("SAssign", lhs.text, [value]);
            }
            if (lhs.tag == "EFieldAccess") {
                if (op == "+=") { return self.node("SCompoundAssign", "Add", [target, value]); }
                return self.node("SFieldAssign", lhs.text, [lhs.children[0], value]);
            }
            if (lhs.tag == "ESubscript") {
                val indices = self.arena[lhs.children[1]].children;
                if (indices.length() == 1) {
                    if (op == "+=") { return self.node("SCompoundAssign", "Add", [target, value]); }
                    return self.node("SSubscriptAssign", "", [lhs.children[0], indices[0], value]);
                }
            }
            self.fail("Invalid assignment target"); return 0;
        }
        return self.node("SExpr", "", [target]);
    }
    def block(var self : Self) : Int {
        self.expect("{"); val values = ast.nodes();
        while (not self.at("}") and self.error == "") { values.push(self.statement()); }
        self.expect("}"); return self.list(values);
    }
    def methods(var self : Self, signature : Bool) : Int {
        self.expect("{"); val values = ast.nodes();
        while (not self.at("}") and self.error == "") {
            var name = "";
            if (self.accept("operator")) {
                name = operator_name(self.take().kind);
                if (name == "") { self.fail("Expected overloadable operator"); }
            } else { self.expect("def"); name = self.expect("ID").text; }
            val params = self.params(); val result = self.annotation();
            if (signature) {
                self.expect(";"); values.push(self.node("MethodSig", name, [params, result]));
            } else { values.push(self.node("Method", name, [params, result, self.block()])); }
        }
        self.expect("}"); return self.list(values);
    }
    def implement_args(var self : Self) : Int {
        val values = ast.nodes();
        if (self.accept("[")) {
            if (not self.at("]")) {
                var more = true;
                while (more and self.error == "") {
                    if (self.at("ID") and not self.ahead(".") and not self.ahead("[") and not self.ahead("...")) {
                        val name = self.take().text;
                        var tag = "TypeParam";
                        if (self.accept(":")) {
                            self.expect("Int"); tag = "IntParam";
                            if (self.accept("...")) { tag = "IntPackParam"; }
                        }
                        values.push(self.leaf(tag, name));
                    } else { values.push(self.type_arg()); }
                    more = self.accept(",");
                }
            }
            self.expect("]");
        }
        return self.list(values);
    }
    def pattern(var self : Self) : Int {
        val name = self.expect("ID").text; val fields = ast.nodes();
        if (self.accept("{")) {
            if (not self.at("}")) {
                var more = true;
                while (more and self.error == "") {
                    val field = self.expect("ID").text; var binding = field;
                    if (self.accept("=")) { binding = self.expect("ID").text; }
                    fields.push(self.node("PatternField", field, [self.leaf("Name", binding)]));
                    more = self.accept(",");
                }
            }
            self.expect("}");
        }
        return self.node("PConstructor", name, [self.list(fields)]);
    }
    def statement(var self : Self) : Int {
        if (self.error != "") { return 0; }
        if (self.accept("module")) {
            val path = self.path(); self.expect(";"); return self.node("SModuleDecl", "", [path]);
        }
        if (self.accept("import")) {
            val path = self.path(); var alias = self.none();
            if (self.accept("as")) { alias = self.some(self.leaf("Name", self.expect("ID").text)); }
            self.expect(";"); return self.node("SImport", "", [self.node("ImportModule", "", [path, alias])]);
        }
        if (self.accept("from")) {
            val path = self.path(); self.expect("import"); val names = ast.nodes();
            var more = true;
            while (more and self.error == "") {
                val name = self.expect("ID").text; var alias = self.none();
                if (self.accept("as")) { alias = self.some(self.leaf("Name", self.expect("ID").text)); }
                names.push(self.node("ImportName", name, [alias])); more = self.accept(",");
            }
            self.expect(";");
            return self.node("SImport", "", [self.node("ImportNames", "", [path, self.list(names)])]);
        }
        if (self.accept("export")) {
            val k = self.peek().kind;
            if (k != "data" and k != "enum" and k != "extern" and k != "type" and k != "trait" and k != "record" and k != "def" and k != "var" and k != "val") {
                self.fail("Expected exportable declaration"); return 0;
            }
            return self.node("SExport", "", [self.statement()]);
        }
        if (self.accept("record")) {
            val name = self.expect("ID").text; val params = self.generic_params();
            return self.node("SRecordDef", name, [params, self.fields(false)]);
        }
        if (self.accept("trait")) {
            val name = self.expect("ID").text; val params = self.generic_params();
            return self.node("STraitDef", name, [params, self.methods(true)]);
        }
        if (self.accept("implement")) {
            val name = self.expect("ID").text; val args = self.implement_args();
            val raw = self.arena[args].children; val converted = ast.nodes();
            if (self.accept("for")) {
                val record_name = self.expect("ID").text; val params = self.generic_params();
                for (i in 0:raw.length()) {
                    val arg = self.arena[raw[i]];
                    var value = raw[i];
                    if (arg.tag == "TypeParam") {
                        value = self.node("TypeArg", "", [self.leaf("TNamedType", arg.text)]);
                    }
                    if (arg.tag == "IntParam" or arg.tag == "IntPackParam") {
                        var tag = "ConstName";
                        if (arg.tag == "IntPackParam") { tag = "ConstPack"; }
                        value = self.node("ConstArg", "", [self.leaf(tag, arg.text)]);
                    }
                    converted.push(value);
                }
                return self.node("STraitImplementDef", name, [self.list(converted), self.leaf("Name", record_name), params, self.methods(false)]);
            }
            for (i in 0:raw.length()) {
                val tag = self.arena[raw[i]].tag;
                if (tag != "TypeParam" and tag != "IntParam" and tag != "IntPackParam") {
                    self.fail("Implementation type parameters must be parameter names");
                }
            }
            return self.node("SImplementDef", name, [args, self.methods(false)]);
        }
        if (self.accept("def")) {
            val name = self.expect("ID").text; val generic = self.generic_params();
            val params = self.params(); val result = self.annotation(); val body = self.block();
            if (self.arena[generic].children.length() == 0) {
                return self.node("SDef", name, [params, result, body]);
            }
            return self.node("SGenericDef", name, [generic, params, result, body]);
        }
        if (self.accept("if")) {
            self.expect("("); val condition = self.expression(0); self.expect(")");
            val yes = self.block(); var no = self.none();
            if (self.accept("else")) { no = self.some(self.block()); }
            return self.node("SIf", "", [condition, yes, no]);
        }
        if (self.accept("while")) {
            self.expect("("); val condition = self.expression(0); self.expect(")");
            return self.node("SWhile", "", [condition, self.block()]);
        }
        if (self.accept("for")) {
            self.expect("("); val name = self.expect("ID").text; self.expect("in");
            val start = self.range_expression(); var iterable = self.node("ForIterableExpr", "", [start]);
            if (self.accept(":")) {
                val stop = self.range_expression(); var step = self.none();
                if (self.accept(":")) { step = self.some(self.range_expression()); }
                iterable = self.node("ForRange", "", [start, stop, step]);
            }
            self.expect(")"); return self.node("SFor", name, [iterable, self.block()]);
        }
        if (self.accept("match")) {
            val value = self.expression(0); self.expect("{"); val cases = ast.nodes();
            while (self.at("case") and self.error == "") {
                self.take(); val pattern = self.pattern(); self.expect("=>");
                var body = 0;
                if (self.at("{")) { body = self.block(); }
                else { val stmt = self.simple(); self.expect(";"); body = self.node("List", "", [stmt]); }
                cases.push(self.node("MatchCase", "", [pattern, body]));
            }
            if (cases.count == 0) { self.fail("Expected at least one match case"); }
            self.expect("}"); return self.node("SMatch", "", [value, self.list(cases)]);
        }
        val stmt = self.simple(); self.expect(";"); return stmt;
    }
    def range_expression(var self : Self) : Int {
        return self.expression(0);
    }
    def program(var self : Self) : Int {
        val values = ast.nodes();
        while (not self.at("EOF") and self.error == "") { values.push(self.statement()); }
        return self.list(values);
    }
}

export def parse(source : String) : ParseResult {
    val scanner = lex.lexer(source);
    val eof = Token("EOF", "", 0, 1, 1);
    val tokens = new Array[Token](str.length(source) + 1, eof);
    var count = 0;
    var scanning = true;
    while (scanning) {
        val token = scanner.next(); tokens[count] = token; count += 1;
        if (token.kind == "EOF") { scanning = false; }
    }
    val parser = Parser(tokens, count, 0, new Array[Node](64, Node("", "", new Array[Int](0))), 0,
        scanner.error, scanner.error_line, scanner.error_column);
    # Node 0 is a safe sentinel on the error path.
    parser.leaf("Error", "");
    val root = parser.program();
    return ParseResult(parser.arena, root, parser.error, parser.error_line, parser.error_column);
}

export def quote(value : String) : String {
    var result = "\"";
    for (i in 0:str.length(value)) {
        val c = str.byte_at(value, i);
        if (c == 34) { result = result + "\\\""; }
        else {
            if (c == 92) { result = result + "\\\\"; }
            else {
                if (c < 32) {
                    result = result + "\\u00" + str.substring("0123456789abcdef", c / 16, 1)
                        + str.substring("0123456789abcdef", c % 16, 1);
                } else { result = result + str.substring(value, i, 1); }
            }
        }
    }
    return result + "\"";
}

def node_json(result : ParseResult, index : Int) : String {
    val node = result.nodes[index];
    var output = "[" + quote(node.tag) + "," + quote(node.text) + ",[";
    for (i in 0:node.children.length()) {
        if (i > 0) { output = output + ","; }
        output = output + node_json(result, node.children[i]);
    }
    return output + "]]";
}

export def to_json(result : ParseResult) : String {
    if (result.error != "") {
        return "{\"error\":" + quote(result.error) + ",\"line\":%d,\"column\":%d}" % (result.line, result.column);
    }
    return node_json(result, result.root);
}
