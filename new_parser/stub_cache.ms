module new_parser.stub_cache;

# Declaration stubs for precompiled modules. Function and method bodies are
# replaced by the None node; parameter, field, result and type nodes remain so
# the checker can rebuild the module interface without reading source.

import new_parser.ast as ast;
import new_parser.cache_format as cache;
import new_parser.parser as parser;
import new_parser.interface_cache as interface_cache;
import new_parser.link_support as support;

val STUB_MAGIC : String = "MLST";
val STUB_VERSION : Int = 1;

record StubBuilder {
    var items : Array[ast.Node],
    var count : Int,
    var map : Array[Int]
}

def builder(size : Int) : StubBuilder {
    return StubBuilder(new Array[ast.Node](64, ast.Node("", "", new Array[Int](0))), 0,
        new Array[Int](size, -1));
}

implement StubBuilder {
    def push(var self : Self, node : ast.Node, source : Int) : Int {
        if (self.count == self.items.length()) {
            val empty = ast.Node("", "", new Array[Int](0));
            val grown = new Array[ast.Node](self.count * 2 + 16, empty);
            for (i in 0:self.count) { grown[i] = self.items[i]; }
            self.items = grown;
        }
        val index = self.count; self.items[index] = node; self.count += 1;
        if (0 <= source and source < self.map.length()) { self.map[source] = index; }
        return index;
    }
    def leaf(var self : Self, tag : String, text : String) : Int {
        return self.push(ast.Node(tag, text, new Array[Int](0)), -1);
    }
    def node(var self : Self, tag : String, text : String, children : Array[Int]) : Int {
        return self.push(ast.Node(tag, text, children), -1);
    }
    def node_at(var self : Self, tag : String, text : String, children : Array[Int], source : Int) : Int {
        return self.push(ast.Node(tag, text, children), source);
    }
    def none(var self : Self) : Int {
        return self.leaf("None", "");
    }
}

export record CachedStubs {
    ok : Bool,
    nodes : Array[ast.Node],
    root : Int,
    map : Array[Int]
}

def copy_subtree(var output : StubBuilder, tree : parser.ParseResult, index : Int) : Int {
    val node = tree.nodes[index];
    val children = new Array[Int](node.children.length(), 0);
    for (i in 0:node.children.length()) { children[i] = copy_subtree(output, tree, node.children[i]); }
    return output.node_at(node.tag, node.text, children, index);
}

def stub_method(var output : StubBuilder, tree : parser.ParseResult, index : Int) : Int {
    val node = tree.nodes[index];
    val params = copy_subtree(output, tree, node.children[0]);
    val result = copy_subtree(output, tree, node.children[1]);
    return output.node_at("Method", node.text, [params, result, output.none()], index);
}

def stub_methods(var output : StubBuilder, tree : parser.ParseResult, list_index : Int) : Int {
    val methods = tree.nodes[list_index].children;
    val children = new Array[Int](methods.length(), 0);
    for (i in 0:methods.length()) { children[i] = stub_method(output, tree, methods[i]); }
    return output.node("List", "", children);
}

def stub_declaration(var output : StubBuilder, tree : parser.ParseResult, index : Int) : Int {
    val node = tree.nodes[index];
    val tag = node.tag;
    if (tag == "STypeAlias" or tag == "SRecordDef" or tag == "SVariantDef" or tag == "SEnumDef"
        or tag == "STraitDef" or tag == "SExternDef") {
        return copy_subtree(output, tree, index);
    }
    if (tag == "SDef") {
        val params = copy_subtree(output, tree, node.children[0]);
        val annotation = tree.nodes[node.children[1]];
        var result = output.leaf("TUnitType", "");
        if (annotation.tag == "Some") { result = copy_subtree(output, tree, annotation.children[0]); }
        return output.node_at("SExternDef", node.text, [params, result], index);
    }
    if (tag == "SGenericDef") {
        val params = copy_subtree(output, tree, node.children[0]);
        val arguments = copy_subtree(output, tree, node.children[1]);
        val result = copy_subtree(output, tree, node.children[2]);
        return output.node_at("SGenericDef", node.text, [params, arguments, result, output.none()], index);
    }
    if (tag == "SVar") {
        val mutable = copy_subtree(output, tree, node.children[0]);
        val annotation = copy_subtree(output, tree, node.children[1]);
        return output.node_at("SStubVar", node.text, [mutable, annotation, output.none()], index);
    }
    if (tag == "SImplementDef") {
        val params = copy_subtree(output, tree, node.children[0]);
        val methods = stub_methods(output, tree, node.children[1]);
        return output.node_at("SImplementDef", node.text, [params, methods], index);
    }
    if (tag == "STraitImplementDef") {
        val params = copy_subtree(output, tree, node.children[0]);
        val owner = copy_subtree(output, tree, node.children[1]);
        val trait_args = copy_subtree(output, tree, node.children[2]);
        val methods = stub_methods(output, tree, node.children[3]);
        return output.node_at("STraitImplementDef", node.text, [params, owner, trait_args, methods], index);
    }
    return output.none();
}

def prune_with_keep(tree : parser.ParseResult, keep : support.Table) : CachedStubs {
    val output = builder(tree.nodes.length());
    val statements = tree.nodes[tree.root].children;
    var declarations = new Array[Int](0, 0);
    for (i in 0:statements.length()) {
        val node = tree.nodes[statements[i]];
        var retained = true;
        if (node.tag == "SDef" or node.tag == "SVar" or node.tag == "STypeAlias"
            or node.tag == "SExternDef" or node.tag == "SGenericDef"
            or node.tag == "SRecordDef" or node.tag == "SVariantDef" or node.tag == "SEnumDef" or node.tag == "STraitDef"
            or node.tag == "SImplementDef" or node.tag == "STraitImplementDef") {
            retained = keep.get(node.text) != "";
        }
        if (retained) {
            val stub = stub_declaration(output, tree, statements[i]);
            val grown = new Array[Int](declarations.length() + 1, 0);
            for (j in 0:declarations.length()) { grown[j] = declarations[j]; }
            grown[declarations.length()] = stub; declarations = grown;
        }
    }
    val root = output.node("List", "", declarations);
    val nodes = new Array[ast.Node](output.count, ast.Node("", "", new Array[Int](0)));
    for (i in 0:output.count) { nodes[i] = output.items[i]; }
    return CachedStubs(true, nodes, root, output.map);
}

export def prune(tree : parser.ParseResult) : CachedStubs {
    val keep = support.table();
    for (i in 0:tree.nodes[tree.root].children.length()) {
        val node = tree.nodes[tree.nodes[tree.root].children[i]];
        keep.put(node.text, "1");
    }
    return prune_with_keep(tree, keep);
}

export def prune_exports(tree : parser.ParseResult, modules : Array[interface_cache.ModuleInterface]) : CachedStubs {
    val keep = support.table();
    for (i in 0:modules.length()) {
        val tables = [modules[i].expr_exports, modules[i].type_exports, modules[i].ctor_exports];
        for (j in 0:tables.length()) {
            val table = tables[j];
            for (k in 0:table.count) { keep.put(table.values[k], "1"); }
        }
    }
    return prune_with_keep(tree, keep);
}

export def to_parse_result(stubs : CachedStubs) : parser.ParseResult {
    return parser.ParseResult(stubs.nodes, stubs.root, "", 0, 0);
}

export def serialize(stubs : CachedStubs) : String {
    val output = cache.builder();
    output.append(STUB_MAGIC); output.u32(STUB_VERSION);
    output.u64(stubs.root);
    output.u64(stubs.map.length());
    for (i in 0:stubs.map.length()) { output.u64(stubs.map[i]); }
    val arena = ast.Arena(stubs.nodes, stubs.nodes.length());
    cache.write_arena(output, arena);
    return output.bytes();
}

export def deserialize(data : String) : CachedStubs {
    val input = cache.reader(data);
    if (input.take(4) != STUB_MAGIC or input.u32() != STUB_VERSION) {
        return CachedStubs(false, new Array[ast.Node](0, ast.Node("", "", new Array[Int](0))), 0, new Array[Int](0));
    }
    val root = input.u64();
    val map_count = input.u64();
    if (not input.ok or map_count < 0 or 4000000 < map_count) {
        return CachedStubs(false, new Array[ast.Node](0, ast.Node("", "", new Array[Int](0))), 0, new Array[Int](0));
    }
    for (i in 0:map_count) { input.u64(); }
    val map = new Array[Int](0, -1);
    val arena = cache.read_arena_unchecked(input);
    if (not input.ok or not input.at_end() or root < 0 or arena.count <= root) {
        return CachedStubs(false, new Array[ast.Node](0, ast.Node("", "", new Array[Int](0))), 0, new Array[Int](0));
    }
    return CachedStubs(true, arena.items, root, map);
}

export def combine(stubs : CachedStubs, user : parser.ParseResult) : parser.ParseResult {
    val offset = stubs.nodes.length();
    val total = offset + user.nodes.length() + 1;
    val nodes = new Array[ast.Node](total, ast.Node("", "", new Array[Int](0)));
    for (i in 0:stubs.nodes.length()) { nodes[i] = stubs.nodes[i]; }
    for (i in 0:user.nodes.length()) {
        val node = user.nodes[i];
        val children = new Array[Int](node.children.length(), 0);
        for (j in 0:node.children.length()) { children[j] = node.children[j] + offset; }
        nodes[offset + i] = ast.Node(node.tag, node.text, children);
    }
    val declarations = new Array[Int](stubs.nodes[stubs.root].children.length() + user.nodes[user.root].children.length(), 0);
    var cursor = 0;
    for (i in 0:stubs.nodes[stubs.root].children.length()) { declarations[cursor] = stubs.nodes[stubs.root].children[i]; cursor += 1; }
    for (i in 0:user.nodes[user.root].children.length()) {
        declarations[cursor] = user.nodes[user.root].children[i] + offset; cursor += 1;
    }
    val root = offset + user.nodes.length();
    nodes[root] = ast.Node("List", "", declarations);
    return parser.ParseResult(nodes, root, user.error, user.line, user.column);
}
