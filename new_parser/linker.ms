module new_parser.linker;

import std.string as str;
import std.fs as fs;
import new_parser.ast as ast;
from new_parser.ast import Node, Nodes, Arena;
import new_parser.parser as parser;
import new_parser.interface_cache as interface_cache;
import new_parser.link_support as support;
from new_parser.link_support import Table;

record Module {
    var name : String,
    path : String,
    var root : String,
    declared : String,
    program : Int,
    body : Int,
    imports : Int,
    exports : Int,
    var state : Int,
    exprs : Table,
    types : Table,
    ctors : Table,
    expr_exports : Table,
    type_exports : Table,
    ctor_exports : Table,
    var subscriptables : Array[String],
    var exported_subscriptables : Array[String]
}

record Scope {
    top_level : Bool,
    values : Array[String],
    types : Array[String],
    expr_names : Table,
    type_names : Table,
    ctor_names : Table,
    aliases : Table,
    subscriptables : Array[String]
}

def scope(env : Scope, top : Bool, values : Array[String], types : Array[String]) : Scope {
    return Scope(top, values, types, env.expr_names, env.type_names, env.ctor_names, env.aliases, env.subscriptables);
}
def empty_module() : Module {
    return Module("", "", "", "", 0, 0, 0, 0, -1, support.table(), support.table(), support.table(),
        support.table(), support.table(), support.table(), new Array[String](0), new Array[String](0));
}

export record SourceInput {
    name : String,
    path : String,
    roots : Array[String],
    source : String
}
def empty_input() : SourceInput { return SourceInput("", "", new Array[String](0), ""); }

export record LinkResult {
    tree : parser.ParseResult,
    module_error : Bool,
    modules : Array[interface_cache.ModuleInterface],
    inputs : Array[SourceInput]
}

record Linker {
    arena : Arena,
    externals : Array[interface_cache.ModuleInterface],
    var roots : Array[String],
    var modules : Array[Module],
    var module_count : Int,
    ordered : Nodes,
    var error : String,
    var error_line : Int,
    var error_column : Int,
    var parse_error : Bool,
    var inputs : Array[SourceInput],
    var input_count : Int
}

implement Linker {
    def remember_input(var self : Self, name : String, path : String, roots : Array[String]) : Unit {
        if (self.input_count == self.inputs.length()) {
            val grown = new Array[SourceInput](self.input_count*2+8, empty_input());
            for (i in 0:self.input_count) { grown[i] = self.inputs[i]; }
            self.inputs = grown;
        }
        self.inputs[self.input_count] = SourceInput(name, path, roots, fs.read_text(path));
        self.input_count += 1;
    }
    def source(self : Self, path : String) : String {
        for (i in 0:self.input_count) { if (self.inputs[i].path == path) { return self.inputs[i].source; } }
        return fs.read_text(path);
    }
    def add_external(var self : Self, item : interface_cache.ModuleInterface) : Unit {
        if (self.find(item.name) >= 0) { return unit; }
        if (self.module_count == self.modules.length()) {
            val placeholder = empty_module();
            val grown = new Array[Module](self.module_count * 2 + 8, placeholder);
            for (i in 0:self.module_count) { grown[i] = self.modules[i]; }
            self.modules = grown;
        }
        val empty = self.arena.list(ast.nodes());
        val index = self.module_count; self.module_count += 1;
        self.modules[index] = Module(item.name, "", "", item.name, empty, empty, empty, empty, 1,
            item.exprs.copy(), item.types.copy(), item.ctors.copy(),
            item.expr_exports.copy(), item.type_exports.copy(), item.ctor_exports.copy(),
            item.subscriptables, item.exported_subscriptables);
    }
    def fail(var self : Self, message : String) : Unit {
        if (self.error == "") { self.error = message; }
    }
    def path(self : Self, index : Int) : String {
        val children = self.arena.items[index].children;
        var result = "";
        for (i in 0:children.length()) {
            if (i > 0) { result = result + "."; }
            result = result + self.arena.items[children[i]].text;
        }
        return result;
    }
    def copy(var self : Self, tree : parser.ParseResult, index : Int) : Int {
        val original = tree.nodes[index]; val children = ast.nodes();
        for (i in 0:original.children.length()) { children.push(self.copy(tree, original.children[i])); }
        return self.arena.node(original.tag, original.text, children.array());
    }
    def find(self : Self, name : String) : Int {
        for (i in 0:self.module_count) { if (self.modules[i].name == name) { return i; } }
        return -1;
    }
    def read(var self : Self, path : String) : Int {
        if (self.error != "") { return 0; }
        if (not fs.exists(path)) { self.fail("Source file not found: " + path); return 0; }
        val tree = parser.parse(self.source(path));
        if (tree.error != "") {
            self.error = path + ": " + tree.error;
            self.error_line = tree.line; self.error_column = tree.column; self.parse_error = true;
            return 0;
        }
        val program = self.copy(tree, tree.root);
        val statements = self.arena.items[program].children;
        val imports = ast.nodes(); val body = ast.nodes(); val exports = ast.nodes();
        var declared = ""; var seen_body = false;
        for (i in 0:statements.length()) {
            val stmt = self.arena.items[statements[i]];
            if (stmt.tag == "SModuleDecl") {
                if (seen_body or imports.count > 0) { self.fail("module declaration must appear before imports and body"); }
                if (declared != "") { self.fail("duplicate module declaration"); }
                declared = self.path(stmt.children[0]);
            } else {
                if (stmt.tag == "SImport") {
                    if (seen_body) { self.fail("imports must appear before the module body"); }
                    imports.push(stmt.children[0]);
                } else {
                    seen_body = true;
                    if (stmt.tag == "SExport") { body.push(stmt.children[0]); exports.push(stmt.children[0]); }
                    else { body.push(statements[i]); }
                }
            }
        }
        if (self.module_count == self.modules.length()) {
            val placeholder = empty_module();
            val grown = new Array[Module](self.module_count * 2 + 8, placeholder);
            for (i in 0:self.module_count) { grown[i] = self.modules[i]; }
            self.modules = grown;
        }
        val index = self.module_count; self.module_count += 1;
        self.modules[index] = Module("", path, "", declared, program, self.arena.list(body), self.arena.list(imports),
            self.arena.list(exports), -1, support.table(), support.table(), support.table(),
            support.table(), support.table(), support.table(), new Array[String](0), new Array[String](0));
        return index;
    }
    def resolve(var self : Self, roots : Array[String], name : String) : Array[String] {
        val relative = support.join(support.split(name, "."), "/") + ".ms";
        for (i in 0:roots.length()) {
            val candidate = support.concat(roots[i], relative);
            if (fs.exists(candidate)) { self.remember_input(name, candidate, roots); return [roots[i], candidate]; }
        }
        self.fail("Module not found: " + name); return ["", ""];
    }
    def entry_root(var self : Self, unit_module : Module) : String {
        var dir = support.dirname(unit_module.path);
        if (unit_module.declared == "") { return dir; }
        val parts = support.split(unit_module.declared, ".");
        val stem = support.stem(unit_module.path);
        if (stem != parts[parts.length() - 1]) {
            self.fail("module name does not match file path: expected " + stem + " but got " + parts[parts.length() - 1]);
        }
        var i = parts.length() - 2;
        while (i >= 0) {
            if (support.basename(dir) != parts[i]) { self.fail("module name does not match file path"); }
            dir = support.dirname(dir); i = i - 1;
        }
        return dir;
    }
    def inferred(self : Self, root : String, path : String) : String {
        var relative = path;
        if (str.starts_with(path, "/")) {
            val prefix = root + "/";
            if (str.starts_with(path, prefix)) {
                relative = str.substring(path, str.length(prefix), str.length(path) - str.length(prefix));
            } else { relative = support.basename(path); }
        }
        if (str.ends_with(relative, ".ms")) { relative = str.substring(relative, 0, str.length(relative) - 3); }
        return support.join(support.split(relative, "/"), ".");
    }
    def collect(var self : Self, unit_module : Module, prefix : String) : Unit {
        val statements = self.arena.items[unit_module.body].children;
        for (i in 0:statements.length()) {
            val stmt = self.arena.items[statements[i]]; val renamed = prefix + stmt.text;
            if (stmt.tag == "STypeAlias" or stmt.tag == "STraitDef" or stmt.tag == "SRecordDef" or (stmt.tag == "SVariantDef" or stmt.tag == "SEnumDef")) {
                unit_module.types.first(stmt.text, renamed);
            }
            if (stmt.tag == "SRecordDef" or stmt.tag == "SGenericDef" or stmt.tag == "SDef" or stmt.tag == "SVar" or stmt.tag == "SExternDef") {
                unit_module.exprs.first(stmt.text, renamed);
            }
            if (stmt.tag == "SRecordDef" or stmt.tag == "SGenericDef") {
                unit_module.subscriptables = support.add(unit_module.subscriptables, renamed);
            }
            if ((stmt.tag == "SVariantDef" or stmt.tag == "SEnumDef")) {
                val ctors = self.arena.items[stmt.children[1]].children;
                for (j in 0:ctors.length()) {
                    val name = self.arena.items[ctors[j]].text;
                    if (stmt.tag == "SEnumDef") { unit_module.types.first(name, prefix + name); }
                    unit_module.exprs.first(name, prefix + name); unit_module.ctors.first(name, prefix + name);
                    unit_module.subscriptables = support.add(unit_module.subscriptables, prefix + name);
                }
            }
        }
    }
    def export_name(var self : Self, table : Table, name : String, value : String) : Unit {
        if (table.get(name) != "") { self.fail("Duplicate imported name: " + name); }
        table.put(name, value);
    }
    def exports(var self : Self, unit_module : Module) : Unit {
        val declarations = self.arena.items[unit_module.exports].children;
        for (i in 0:declarations.length()) {
            val stmt = self.arena.items[declarations[i]]; val name = stmt.text;
            if (stmt.tag == "STypeAlias" or stmt.tag == "STraitDef" or stmt.tag == "SRecordDef" or (stmt.tag == "SVariantDef" or stmt.tag == "SEnumDef")) {
                self.export_name(unit_module.type_exports, name, unit_module.types.get(name));
            }
            if (stmt.tag == "SRecordDef" or stmt.tag == "SGenericDef" or stmt.tag == "SDef" or stmt.tag == "SExternDef" or stmt.tag == "SVar") {
                val renamed = unit_module.exprs.get(name);
                self.export_name(unit_module.expr_exports, name, renamed);
                if (stmt.tag == "SRecordDef" or stmt.tag == "SGenericDef") {
                    unit_module.exported_subscriptables = support.add(unit_module.exported_subscriptables, renamed);
                }
            }
            if ((stmt.tag == "SVariantDef" or stmt.tag == "SEnumDef")) {
                val ctors = self.arena.items[stmt.children[1]].children;
                for (j in 0:ctors.length()) {
                    val ctor = self.arena.items[ctors[j]].text; val renamed = unit_module.exprs.get(ctor);
                    if (stmt.tag == "SEnumDef") { self.export_name(unit_module.type_exports, ctor, unit_module.types.get(ctor)); }
                    self.export_name(unit_module.expr_exports, ctor, renamed);
                    self.export_name(unit_module.ctor_exports, ctor, renamed);
                    unit_module.exported_subscriptables = support.add(unit_module.exported_subscriptables, renamed);
                }
            }
        }
    }
    def environment(var self : Self, unit_module : Module) : Scope {
        val exprs = unit_module.exprs.copy(); val types = unit_module.types.copy(); val ctors = unit_module.ctors.copy();
        val aliases = support.table(); var subs = unit_module.subscriptables;
        var seen = new Array[String](0);
        for (i in 0:exprs.count) { seen = support.add(seen, exprs.keys[i]); }
        for (i in 0:types.count) { seen = support.add(seen, types.keys[i]); }
        val imports = self.arena.items[unit_module.imports].children;
        for (i in 0:imports.length()) {
            val declaration = self.arena.items[imports[i]];
            val name = self.path(declaration.children[0]); val dep_id = self.find(name);
            if (dep_id < 0) { self.fail("Module not found: " + name); return Scope(true, seen, seen, exprs, types, ctors, aliases, subs); }
            val dep = self.modules[dep_id];
            if (declaration.tag == "ImportModule") {
                val alias_option = self.arena.items[declaration.children[1]];
                val parts = support.split(name, "."); var alias = parts[parts.length() - 1];
                if (alias_option.tag == "Some") { alias = self.arena.items[alias_option.children[0]].text; }
                if (support.has(seen, alias) or aliases.get(alias) != "") { self.fail("Duplicate imported module alias: " + alias); }
                seen = support.add(seen, alias); aliases.put(alias, name);
                subs = support.merge(subs, dep.exported_subscriptables);
            } else {
                val bindings = self.arena.items[declaration.children[1]].children;
                for (j in 0:bindings.length()) {
                    val binding = self.arena.items[bindings[j]]; var local_name = binding.text;
                    val alias = self.arena.items[binding.children[0]];
                    if (alias.tag == "Some") { local_name = self.arena.items[alias.children[0]].text; }
                    val expr = dep.expr_exports.get(binding.text); val typ = dep.type_exports.get(binding.text);
                    val ctor = dep.ctor_exports.get(binding.text);
                    if (expr == "" and typ == "" and ctor == "") { self.fail("Unbound export " + binding.text + " in module " + name); }
                    if (support.has(seen, local_name)) { self.fail("Imported name conflicts with existing top-level name: " + local_name); }
                    seen = support.add(seen, local_name);
                    if (expr != "") {
                        exprs.put(local_name, expr);
                        if (support.has(dep.exported_subscriptables, expr)) { subs = support.add(subs, expr); }
                    }
                    if (typ != "") { types.put(local_name, typ); }
                    if (ctor != "") { ctors.put(local_name, ctor); subs = support.add(subs, ctor); }
                }
            }
        }
        subs = support.add(support.add(subs, "Array"), "Tuple");
        return Scope(true, new Array[String](0), new Array[String](0), exprs, types, ctors, aliases, subs);
    }
    def load(var self : Self, requested : String, path : String, root : String, entry : Int) : Int {
        if (self.error != "") { return 0; }
        val existing = self.find(requested);
        if (existing >= 0) {
            if (self.modules[existing].state == 0) { self.fail("Circular module import detected: " + requested); }
            return existing;
        }
        var id = entry;
        if (id < 0) { id = self.read(path); }
        if (self.error != "") { return 0; }
        val unit_module = self.modules[id]; unit_module.name = requested; unit_module.root = root; unit_module.state = 0;
        if (unit_module.declared != "" and unit_module.declared != requested) {
            self.fail("Module name mismatch: expected " + requested + " but file declares " + unit_module.declared); return id;
        }
        var prefix = support.prefix(requested);
        if (entry >= 0) { prefix = support.prefix(""); }
        self.collect(unit_module, prefix);
        val roots = support.merge([root], self.roots);
        val imports = self.arena.items[unit_module.imports].children;
        for (i in 0:imports.length()) {
            if (self.error == "") {
                val declaration = self.arena.items[imports[i]]; val name = self.path(declaration.children[0]);
                val existing = self.find(name);
                if (existing >= 0) {
                    if (self.modules[existing].state == 0) { self.fail("Circular module import detected: " + name); }
                } else {
                    val resolved = self.resolve(roots, name);
                    if (self.error == "") { self.load(name, resolved[1], resolved[0], -1); }
                }
            }
        }
        if (self.error != "") { return id; }
        val env = self.environment(unit_module);
        val linked = self.block(unit_module.body, env);
        self.exports(unit_module);
        unit_module.state = 1;
        val statements = self.arena.items[linked].children;
        for (i in 0:statements.length()) { self.ordered.push(statements[i]); }
        return id;
    }
    def expr_name(self : Self, env : Scope, name : String) : String {
        if (support.has(env.values, name)) { return name; }
        var renamed = env.expr_names.get(name);
        if (renamed == "") { renamed = env.ctor_names.get(name); }
        if (renamed == "" or str.starts_with(renamed, "__mod___")) { return name; }
        return renamed;
    }
    def type_name(self : Self, env : Scope, name : String) : String {
        if (support.has(env.types, name)) { return name; }
        val renamed = env.type_names.get(name);
        if (renamed == "" or str.starts_with(renamed, "__mod___")) { return name; }
        return renamed;
    }
    def ctor_name(self : Self, env : Scope, name : String) : String {
        val renamed = env.ctor_names.get(name);
        if (renamed == "") { return self.type_name(env, name); }
        if (str.starts_with(renamed, "__mod___")) { return name; }
        return renamed;
    }
    def member(var self : Self, env : Scope, alias : String, field : String, is_type : Bool) : String {
        val name = env.aliases.get(alias);
        if (name == "") { self.fail("Unknown module alias: " + alias); return field; }
        val id = self.find(name);
        if (id < 0) { self.fail("Module not found: " + name); return field; }
        val dep = self.modules[id]; var renamed = "";
        if (is_type) { renamed = dep.type_exports.get(field); }
        else {
            renamed = dep.expr_exports.get(field);
            if (renamed == "") { renamed = dep.ctor_exports.get(field); }
        }
        if (renamed == "") { self.fail("Unbound export " + field + " in module " + name); return field; }
        return renamed;
    }
    def generic_names(self : Self, index : Int, names : Array[String]) : Array[String] {
        val params = self.arena.items[index].children; var result = names;
        for (i in 0:params.length()) { result = support.add(result, self.arena.items[params[i]].text); }
        return result;
    }
    def generic_parameters(var self : Self, index : Int, env : Scope) : Int {
        val params = self.arena.items[index].children; val rewritten = ast.nodes();
        for (i in 0:params.length()) {
            val param = self.arena.items[params[i]]; var value = params[i];
            if (param.tag == "TypeParam" and param.children.length() > 0) {
                value = self.arena.node(param.tag, param.text, [self.typ(param.children[0], env)]);
            }
            rewritten.push(value);
        }
        return self.arena.list(rewritten);
    }
    def param_names(self : Self, index : Int, names : Array[String]) : Array[String] {
        return self.generic_names(index, names);
    }
    def type_list(var self : Self, index : Int, env : Scope) : Int {
        val children = self.arena.items[index].children; val values = ast.nodes();
        for (i in 0:children.length()) { values.push(self.typ(children[i], env)); }
        return self.arena.list(values);
    }
    def typ(var self : Self, index : Int, env : Scope) : Int {
        if (self.error != "") { return 0; }
        val node = self.arena.items[index]; val tag = node.tag; val children = node.children;
        if (tag == "TNamedType") { return self.arena.leaf(tag, self.type_name(env, node.text)); }
        if (tag == "TAppliedType") {
            return self.arena.node(tag, self.type_name(env, node.text), [self.type_list(children[0], env)]);
        }
        if (tag == "TQualifiedType" or tag == "TQualifiedAppliedType") {
            val path = self.arena.items[children[0]].children;
            if (path.length() != 2) { self.fail("Unsupported qualified type path: " + self.path(children[0])); return 0; }
            val name = self.member(env, self.arena.items[path[0]].text, self.arena.items[path[1]].text, true);
            if (tag == "TQualifiedType") { return self.arena.leaf("TNamedType", name); }
            return self.arena.node("TAppliedType", name, [self.type_list(children[1], env)]);
        }
        if (tag == "TTupleType") { return self.arena.node(tag, "", [self.type_list(children[0], env)]); }
        if (tag == "ConstArg") {
            val constant = self.arena.items[children[0]];
            if (constant.tag == "ConstName" and not support.has(env.types, constant.text) and not support.has(env.values, constant.text)) {
                val renamed = self.type_name(env, constant.text);
                if (renamed != "") { return self.arena.node(tag, "", [self.arena.leaf("ConstName", renamed)]); }
            }
            return index;
        }
        # TypeArg, arrays, function arrows and Some type annotations recurse.
        val values = ast.nodes();
        for (i in 0:children.length()) { values.push(self.typ(children[i], env)); }
        return self.arena.node(tag, node.text, values.array());
    }
    def fields(var self : Self, index : Int, env : Scope) : Int {
        val fields = self.arena.items[index].children; val result = ast.nodes();
        for (i in 0:fields.length()) {
            val field = self.arena.items[fields[i]];
            result.push(self.arena.node(field.tag, field.text, [field.children[0], self.typ(field.children[1], env)]));
        }
        return self.arena.list(result);
    }
    def expr_list(var self : Self, index : Int, env : Scope, typeish : Bool) : Int {
        val items = self.arena.items[index].children; val result = ast.nodes();
        for (i in 0:items.length()) { result.push(self.expr(items[i], env, typeish)); }
        return self.arena.list(result);
    }
    def args(var self : Self, index : Int, env : Scope) : Int {
        val items = self.arena.items[index].children; val result = ast.nodes();
        for (i in 0:items.length()) {
            val arg = self.arena.items[items[i]];
            result.push(self.arena.node(arg.tag, arg.text, [self.expr(arg.children[0], env, false)]));
        }
        return self.arena.list(result);
    }
    def expr(var self : Self, index : Int, env : Scope, typeish : Bool) : Int {
        if (self.error != "") { return 0; }
        val node = self.arena.items[index]; val tag = node.tag; val c = node.children;
        if (tag == "None") { return index; }
        if (tag == "Some") { return self.arena.node(tag, "", [self.expr(c[0], env, typeish)]); }
        if (tag == "EVar") {
            var name = node.text;
            if (typeish) {
                if (not support.has(env.types, name) and not support.has(env.values, name)) {
                    val renamed = env.type_names.get(name);
                    if (renamed != "") { name = renamed; }
                }
            } else { name = self.expr_name(env, name); }
            return self.arena.leaf(tag, name);
        }
        if (tag == "EFieldAccess") {
            val base = self.arena.items[c[0]];
            if (base.tag == "EVar" and not support.has(env.values, base.text) and env.aliases.get(base.text) != "") {
                return self.arena.leaf("EVar", self.member(env, base.text, node.text, typeish));
            }
            return self.arena.node(tag, node.text, [self.expr(c[0], env, typeish)]);
        }
        if (tag == "ELambda") {
            val param = self.arena.items[c[0]];
            val inner = scope(env, false, support.add(env.values, param.text), env.types);
            val rewritten = self.arena.node(param.tag, param.text, [param.children[0], self.typ(param.children[1], inner)]);
            return self.arena.node(tag, "", [rewritten, self.expr(c[1], inner, typeish)]);
        }
        if (tag == "ECall") {
            return self.arena.node(tag, "", [self.expr(c[0], env, typeish), self.args(c[1], env)]);
        }
        if (tag == "ESubscript") {
            val base = self.expr(c[0], env, typeish); val rewritten = self.arena.items[base];
            var types = typeish;
            if (rewritten.tag == "EVar" and support.has(env.subscriptables, rewritten.text)) { types = true; }
            return self.arena.node(tag, "", [base, self.expr_list(c[1], env, types)]);
        }
        if (tag == "ETupleLiteral" or tag == "EArrayLiteral") {
            return self.arena.node(tag, "", [self.expr_list(c[0], env, typeish)]);
        }
        if (tag == "ENewArray") {
            return self.arena.node(tag, "", [self.typ(c[0], env), self.expr(c[1], env, typeish), self.expr(c[2], env, typeish)]);
        }
        # Literals, unary and binary expressions retain their tags and operators.
        val result = ast.nodes();
        for (i in 0:c.length()) { result.push(self.expr(c[i], env, typeish)); }
        return self.arena.node(tag, node.text, result.array());
    }
    def methods(var self : Self, index : Int, env : Scope) : Int {
        val methods = self.arena.items[index].children; val result = ast.nodes();
        for (i in 0:methods.length()) {
            val method = self.arena.items[methods[i]]; val c = method.children;
            val params = self.fields(c[0], env); val return_type = self.typ(c[1], env);
            if (method.tag == "MethodSig") { result.push(self.arena.node(method.tag, method.text, [params, return_type])); }
            else {
                val inner = scope(env, false, self.param_names(c[0], env.values), env.types);
                result.push(self.arena.node(method.tag, method.text, [params, return_type, self.block(c[2], inner)]));
            }
        }
        return self.arena.list(result);
    }
    def block(var self : Self, index : Int, env : Scope) : Int {
        if (self.error != "") { return 0; }
        val original = self.arena.items[index];
        if (original.tag == "None") { return index; }
        if (original.tag == "Some") { return self.arena.node("Some", "", [self.block(original.children[0], env)]); }
        val items = original.children; val result = ast.nodes(); var current = env;
        for (i in 0:items.length()) {
            val stmt = self.arena.items[items[i]];
            result.push(self.stmt(items[i], current));
            if (not current.top_level and (stmt.tag == "SVar" or stmt.tag == "SDef" or stmt.tag == "SGenericDef" or stmt.tag == "SExternDef")) {
                current = scope(current, false, support.add(current.values, stmt.text), current.types);
            }
        }
        return self.arena.list(result);
    }
    def stmt(var self : Self, index : Int, env : Scope) : Int {
        if (self.error != "") { return 0; }
        val node = self.arena.items[index]; val tag = node.tag; val c = node.children; var name = node.text;
        if (tag == "SModuleDecl" or tag == "SImport" or tag == "SExport") {
            self.fail("internal error: module directives should be stripped before rewriting"); return 0;
        }
        if (tag == "STypeAlias" or tag == "SVariantDef" or tag == "SEnumDef" or tag == "SRecordDef" or tag == "STraitDef") {
            if (env.top_level) { name = self.type_name(env, name); }
            var types = self.generic_names(c[0], env.types);
            if (tag == "STraitDef") { types = support.add(types, "Self"); }
            val inner = scope(env, false, env.values, types);
            val generic = self.generic_parameters(c[0], inner);
            if (tag == "STypeAlias") { return self.arena.node(tag, name, [generic, self.typ(c[1], inner)]); }
            if (tag == "SRecordDef") { return self.arena.node(tag, name, [generic, self.fields(c[1], inner)]); }
            if (tag == "STraitDef") { return self.arena.node(tag, name, [generic, self.methods(c[1], inner)]); }
            val ctors = self.arena.items[c[1]].children; val values = ast.nodes();
            for (i in 0:ctors.length()) {
                val ctor = self.arena.items[ctors[i]];
                values.push(self.arena.node(ctor.tag, self.ctor_name(env, ctor.text), [self.fields(ctor.children[0], inner)]));
            }
            return self.arena.node(tag, name, [generic, self.arena.list(values)]);
        }
        if (tag == "SImplementDef") {
            val types = support.add(self.generic_names(c[0], env.types), "Self");
            val inner = scope(env, false, env.values, types);
            return self.arena.node(tag, self.type_name(env, name), [self.generic_parameters(c[0], inner), self.methods(c[1], inner)]);
        }
        if (tag == "STraitImplementDef") {
            val types = support.add(self.generic_names(c[2], env.types), "Self");
            val inner = scope(env, false, env.values, types);
            val record_name = self.arena.items[c[1]].text;
            return self.arena.node(tag, self.type_name(env, name), [self.type_list(c[0], inner),
                self.arena.leaf("Name", self.type_name(env, record_name)), self.generic_parameters(c[2], inner), self.methods(c[3], inner)]);
        }
        if (tag == "SDef" or tag == "SGenericDef") {
            var offset = 0; var types = env.types;
            if (tag == "SGenericDef") { offset = 1; types = self.generic_names(c[0], types); }
            var values = env.values; val renamed = env.expr_names.get(name);
            if (not env.top_level or renamed == "" or renamed == name or str.starts_with(renamed, "__mod___")) {
                values = support.add(values, name);
            }
            values = self.param_names(c[offset], values);
            val inner = scope(env, false, values, types);
            if (env.top_level) { name = self.expr_name(env, name); }
            val params = self.fields(c[offset], inner); val typ = self.typ(c[offset + 1], inner);
            var body = 0;
            if (self.arena.items[c[offset+2]].tag == "ExternBody") { body = self.arena.leaf("ExternBody", name); }
            else { body = self.block(c[offset + 2], inner); }
            if (tag == "SGenericDef") { return self.arena.node(tag, name, [self.generic_parameters(c[0], inner), params, typ, body]); }
            return self.arena.node(tag, name, [params, typ, body]);
        }
        if (tag == "SExternDef") {
            if (env.top_level) { name = self.expr_name(env, name); }
            return self.arena.node(tag, name, [self.fields(c[0], env), self.typ(c[1], env)]);
        }
        if (tag == "SVar") {
            if (env.top_level) { name = self.expr_name(env, name); }
            return self.arena.node(tag, name, [c[0], self.typ(c[1], env), self.expr(c[2], env, false)]);
        }
        if (tag == "SAssign") { return self.arena.node(tag, self.expr_name(env, name), [self.expr(c[0], env, false)]); }
        if (tag == "SCompoundAssign") { return self.arena.node(tag, name, [self.expr(c[0], env, false), self.expr(c[1], env, false)]); }
        if (tag == "SIf") {
            return self.arena.node(tag, "", [self.expr(c[0], env, false), self.block(c[1], env), self.block(c[2], env)]);
        }
        if (tag == "SWhile") { return self.arena.node(tag, "", [self.expr(c[0], env, false), self.block(c[1], env)]); }
        if (tag == "SFor") {
            val iterable = self.arena.items[c[0]]; val args = ast.nodes();
            for (i in 0:iterable.children.length()) { args.push(self.expr(iterable.children[i], env, false)); }
            val rewritten = self.arena.node(iterable.tag, "", args.array());
            val inner = scope(env, false, support.add(env.values, name), env.types);
            return self.arena.node(tag, name, [rewritten, self.block(c[1], inner)]);
        }
        if (tag == "SMatch") {
            val cases = self.arena.items[c[1]].children; val result = ast.nodes();
            for (i in 0:cases.length()) {
                val branch = self.arena.items[cases[i]]; val pattern = self.arena.items[branch.children[0]];
                val fields = self.arena.items[pattern.children[0]].children; var values = env.values;
                for (j in 0:fields.length()) {
                    val field = self.arena.items[fields[j]];
                    values = support.add(values, self.arena.items[field.children[0]].text);
                }
                val rewritten = self.arena.node(pattern.tag, self.ctor_name(env, pattern.text), pattern.children);
                val inner = scope(env, env.top_level, values, env.types);
                result.push(self.arena.node(branch.tag, "", [rewritten, self.block(branch.children[1], inner)]));
            }
            return self.arena.node(tag, "", [self.expr(c[0], env, false), self.arena.list(result)]);
        }
        if (tag == "SCall") { return self.arena.node(tag, "", [self.expr(c[0], env, false), self.args(c[1], env)]); }
        # Print/return/expr and field/subscript assignments contain expression children.
        val result = ast.nodes();
        for (i in 0:c.length()) { result.push(self.expr(c[i], env, false)); }
        return self.arena.node(tag, name, result.array());
    }
    def module_interfaces(self : Self) : Array[interface_cache.ModuleInterface] {
        val result = new Array[interface_cache.ModuleInterface](self.module_count, interface_cache.empty_module_interface());
        for (i in 0:self.module_count) {
            val item = self.modules[i];
            result[i] = interface_cache.ModuleInterface(item.name, item.exprs, item.types, item.ctors,
                item.expr_exports, item.type_exports, item.ctor_exports,
                item.subscriptables, item.exported_subscriptables);
        }
        return result;
    }
    def link(var self : Self, mode : String, input : String) : Int {
        for (i in 0:self.externals.length()) { self.add_external(self.externals[i]); }
        var path = input; var root = ""; var requested = "";
        if (mode == "module") {
            val parts = support.split(input, ".");
            for (i in 0:parts.length()) {
                if (parts[i] == "") { self.fail("Invalid module name: " + input); return 0; }
            }
            val resolved = self.resolve(self.roots, input); root = resolved[0]; path = resolved[1]; requested = input;
        } else {
            if (mode != "file") { self.fail("Invalid linker mode: " + mode); return 0; }
        }
        if (self.error != "") { return 0; }
        val entry = self.read(path);
        if (self.error != "") { return 0; }
        val unit_module = self.modules[entry];
        if (mode == "file") {
            root = self.entry_root(unit_module);
            self.roots = support.merge([root], self.roots);
            requested = unit_module.declared;
            if (requested == "") { requested = self.inferred(root, path); }
        }
        if (self.error != "") { return 0; }
        if (unit_module.declared == "" and self.arena.items[unit_module.imports].children.length() == 0
            and self.arena.items[unit_module.exports].children.length() == 0) { return unit_module.program; }
        self.load(requested, path, root, entry);
        return self.arena.list(self.ordered);
    }
}

export def link_with_modules(mode : String, input : String, roots : Array[String],
    externals : Array[interface_cache.ModuleInterface]) : LinkResult {
    val placeholder = empty_module();
    val linker = Linker(ast.arena(), externals, roots, new Array[Module](8, placeholder), 0, ast.nodes(), "", 0, 0, false,
        new Array[SourceInput](8, empty_input()), 0);
    val root = linker.link(mode, input);
    val inputs = new Array[SourceInput](linker.input_count, empty_input());
    for (i in 0:inputs.length()) { inputs[i] = linker.inputs[i]; }
    return LinkResult(parser.ParseResult(linker.arena.items, root, linker.error, linker.error_line, linker.error_column),
        not linker.parse_error, linker.module_interfaces(), inputs);
}

export def link(mode : String, input : String, roots : Array[String]) : LinkResult {
    return link_with_modules(mode, input, roots, new Array[interface_cache.ModuleInterface](0, interface_cache.empty_module_interface()));
}

export def to_json(result : LinkResult) : String {
    if (result.tree.error != "" and result.module_error) {
        return "{\"kind\":\"module\",\"error\":" + parser.quote(result.tree.error) + "}";
    }
    return parser.to_json(result.tree);
}
