module new_compiler.stdlib_cache;

# Builds one precompiled snapshot for the whole standard library. The source
# cache itself is never written; only declaration stubs, module interfaces and
# a GeneratorBase (image + pools) are persisted.

import std.fs as fs;
import std.process as process;
import std.string as str;
import std.debug as debug;
import new_parser.ast as ast;
import new_parser.tensor_support as tensor;
import new_parser.link_support as support;
import new_parser.linker as linker;
import new_parser.parser as parser;
import new_parser.typechecker as checker;
import new_parser.stub_cache as stub_cache;
import new_parser.interface_cache as interface_cache;
import new_compiler.codegen as codegen;
import new_compiler.codegen_cache as codegen_cache;
import new_parser.library as library;
import new_parser.type_support as typesupport;
import new_compiler.metadata_ast as metadata_ast;
import new_compiler.bytecode as bc;
import new_parser.cache_format as cache_format;
import new_compiler.source_fingerprint as fingerprint;

export record Snapshot {
    ok : Bool,
    stubs : stub_cache.CachedStubs,
    interfaces : interface_cache.CachedModules,
    base : codegen_cache.CachedGenerator,
    cached_library : library.CachedLibrary
}

record Strings {
    var items : Array[String],
    var count : Int
}
def strings() : Strings { return Strings(new Array[String](64, ""), 0); }
def push(var value : Strings, item : String) : Unit {
    if (value.count == value.items.length()) {
        val grown = new Array[String](value.count * 2 + 16, "");
        for (i in 0:value.count) { grown[i] = value.items[i]; }
        value.items = grown;
    }
    value.items[value.count] = item; value.count += 1;
}
def array(value : Strings) : Array[String] {
    val result = new Array[String](value.count, "");
    for (i in 0:value.count) { result[i] = value.items[i]; }
    return result;
}

export def empty_snapshot() : Snapshot {
    return Snapshot(false, stub_cache.CachedStubs(false, new Array[ast.Node](0, ast.Node("", "", new Array[Int](0))), 0, new Array[Int](0)),
        interface_cache.CachedModules(false, new Array[interface_cache.ModuleInterface](0, interface_cache.empty_module_interface())), codegen_cache.CachedGenerator(false, codegen_cache.empty_base()), library.CachedLibrary(false, library.empty()));
}

def cache_directory() : String {
    val configured = process.environment("MULANG_CACHE_DIR");
    if (configured != "") { return configured; }
    val home = process.environment("HOME");
    if (home == "") { return ""; }
    return home + "/.cache/mulang";
}

def number(text : String) : Int {
    var result = 0;
    for (i in 0:str.length(text)) { result = result * 10 + str.byte_at(text, i) - 48; }
    return result;
}

def decode(text : String) : Array[String] {
    val request = support.Request(text, 0, "");
    val count_text = request.field();
    if (request.error != "" or count_text == "") { return new Array[String](0, ""); }
    val count = number(count_text);
    if (count < 0 or str.length(text) < count) { return new Array[String](0, ""); }
    val result = new Array[String](count, "");
    for (i in 0:count) { result[i] = request.field(); }
    return result;
}

def find_root(roots : Array[String]) : String {
    for (i in 0:roots.length()) {
        val root = roots[i];
        if (fs.exists(support.concat(root, "std"))) { return root; }
        if (str.ends_with(root, "/stdlib") and fs.exists(support.concat(root, "std"))) { return root; }
    }
    return "";
}

def scan(root : String, path : String, prefix : String, modules : Strings, files : Strings) : Unit {
    val names = decode(fs.entries(path));
    for (i in 0:names.length()) {
        val name = names[i];
        if (name == "" or name == "." or name == "..") { continue; }
        val full = support.concat(path, name);
        var module_name = name;
        if (prefix != "") { module_name = prefix + "." + name; }
        if (fs.is_directory(full)) { scan(root, full, module_name, modules, files); }
        else {
            if (str.ends_with(name, ".ms")) {
                val text = fs.read_text(full);
                push(files, full); push(modules, str.substring(module_name, 0, str.length(module_name) - 3));
                push(files, text);
            }
        }
    }
}

def module_path(name : String) : String {
    var result = "";
    for (i in 0:str.length(name)) {
        if (str.byte_at(name, i) == 46) { result = result + "/"; } else { result = result + str.substring(name, i, 1); }
    }
    return result;
}

def import_name(tree : parser.ParseResult, index : Int) : String {
    val node = tree.nodes[index];
    var result = "";
    for (i in 0:node.children.length()) {
        if (i > 0) { result = result + "."; }
        result = result + tree.nodes[node.children[i]].text;
    }
    return result;
}

export def imports(source : String) : Array[String] {
    val result = strings();
    val tree = parser.parse(source);
    if (tree.error != "") { return new Array[String](0, ""); }
    val root = tree.nodes[tree.root];
    for (i in 0:root.children.length()) {
        val node = tree.nodes[root.children[i]];
        if (node.tag == "SImport") {
            val declaration = tree.nodes[node.children[0]];
            push(result, import_name(tree, declaration.children[0]));
        }
    }
    return array(result);
}

var producer_fingerprint = "";
def producer() : String {
    if (producer_fingerprint == "") {
        val path = process.bytecode();
        if (path == "" or not fs.exists(path)) { return ""; }
        producer_fingerprint = fingerprint.digest(fs.read_text(path));
    }
    return producer_fingerprint;
}

def cache_key(roots : Array[String], root : String, requested : Array[String]) : String {
    val output = cache_format.builder();
    output.text("cache-v5"); output.text(producer()); output.text(fs.absolute(root));
    output.u64(roots.length());
    for (i in 0:roots.length()) { output.text(fingerprint.root_path(roots[i])); }
    output.u64(requested.length());
    for (i in 0:requested.length()) {
        val name = requested[i];
        output.text(name);
        val path = support.concat(root, module_path(name) + ".ms");
        # A newly added direct module can enter the snapshot without changing
        # any of the previous inputs, so membership is part of the lookup key.
        if (fs.exists(path)) { output.text(fs.absolute(path)); } else { output.text(""); }
    }
    return fingerprint.digest(output.bytes());
}

def valid_inputs(directory : String, key : String) : Bool {
    val files = ["inputs", "stubs", "iface", "base", "library"];
    for (i in 0:files.length()) { if (not fs.exists(support.concat(directory, files[i]))) { return false; } }
    return fingerprint.matches(fs.read_text(support.concat(directory, "inputs")), key);
}

def validated_directory(roots : Array[String], requested : Array[String]) : String {
    val root = find_root(roots); val cache = cache_directory();
    if (root == "" or cache == "" or producer() == "") { return ""; }
    val key = cache_key(roots, root, requested);
    val directory = cache + "/stdlib-" + key;
    if (not valid_inputs(directory, key)) { return ""; }
    return directory;
}

def type_map(checked : checker.CheckResult) : support.Table {
    val result = support.table();
    for (i in 1:checked.types.count) {
        val node = checked.types.items[i];
        if (node.tag == "Record" or node.tag == "Variant" or node.tag == "Trait") {
            result.put(node.text, "%d" % (i,));
        }
    }
    return result;
}

def resolve_type(tree : parser.ParseResult, index : Int, types : support.Table) : Int {
    val node = tree.nodes[index];
    if (node.tag == "Some") { return resolve_type(tree, node.children[0], types); }
    if (node.tag == "TIntType") { return 1; }
    if (node.tag == "TFloatType") { return 2; }
    if (node.tag == "TDoubleType") { return 3; }
    if (node.tag == "TBoolType") { return 4; }
    if (node.tag == "TStringType") { return 5; }
    if (node.tag == "TUnitType") { return 6; }
    if (node.tag == "TNamedType" or node.tag == "TAppliedType") {
        val found = types.get(node.text);
        if (found != "") { return bc.integer(found); }
    }
    return 0;
}

def field_info(tree : parser.ParseResult, list_index : Int, types : support.Table) : Array[Int] {
    val fields = tree.nodes[list_index].children;
    val result = new Array[Int](fields.length(), 0);
    for (i in 0:fields.length()) { result[i] = resolve_type(tree, tree.nodes[fields[i]].children[1], types); }
    return result;
}

def field_names(tree : parser.ParseResult, list_index : Int) : Array[String] {
    val fields = tree.nodes[list_index].children;
    val result = new Array[String](fields.length(), "");
    for (i in 0:fields.length()) { result[i] = tree.nodes[fields[i]].text; }
    return result;
}

def add_shape_descriptors(modules : Array[interface_cache.ModuleInterface], checked : checker.CheckResult, types : support.Table) : library.Library {
    var result = library.Library("cache-v5", "", checked.types,
        new Array[library.Symbol](0, library.Symbol("", "", "", 0, 0, 0, 0)),
        new Array[library.Descriptor](0, library.Descriptor("", "", "", 0, 0, new Array[Int](0), new Array[String](0), new Array[Int](0), new Array[Int](0), 0)));
    val base = checked.base;
    for (i in 0:checked.tree.nodes[checked.tree.root].children.length()) {
        val node = checked.tree.nodes[checked.tree.nodes[checked.tree.root].children[i]];
        if (node.tag != "SRecordDef") { continue; }
        val name = node.text;
        val fields = node.children[1];
        var record_type = 0;
        val found_type = types.get(name);
        if (found_type != "") { record_type = bc.integer(found_type); }
        result = library.add_descriptor(result, library.Descriptor("record", name, "", record_type, field_names(checked.tree, fields).length(),
            field_info(checked.tree, fields, types), field_names(checked.tree, fields), field_info(checked.tree, fields, types), new Array[Int](0), 0));
    }
    for (i in 1:base.variants.count) {
        val name = base.variants.keys[i]; val node = checked.tree.nodes[base.variants.values[i]];
        val ctors = checked.tree.nodes[node.children[1]].children;
        for (j in 0:ctors.length()) {
            val ctor = checked.tree.nodes[ctors[j]];
            result = library.add_descriptor(result, library.Descriptor("constructor", ctor.text, name, resolve_type(checked.tree, node.children[1], types), 0,
                new Array[Int](0), field_names(checked.tree, ctor.children[0]), field_info(checked.tree, ctor.children[0], types), new Array[Int](0), 0));
        }
    }
    for (i in 1:base.traits.count) {
        val name = base.traits.keys[i]; val node = checked.tree.nodes[base.traits.values[i]];
        val methods = checked.tree.nodes[node.children[1]].children;
        val names = new Array[String](methods.length(), ""); val arities = new Array[Int](methods.length(), 0); val results = new Array[Int](methods.length(), 0);
        for (j in 0:methods.length()) {
            val method = checked.tree.nodes[methods[j]]; names[j] = method.text;
            arities[j] = checked.tree.nodes[method.children[0]].children.length() - 1;
            results[j] = resolve_type(checked.tree, method.children[1], types);
        }
        var trait_type = 0; val found_trait = types.get(name); if (found_trait != "") { trait_type = bc.integer(found_trait); }
        result = library.add_descriptor(result, library.Descriptor("trait", name, "", trait_type, methods.length(),
            new Array[Int](0), names, results, arities, 0));
    }
    for (i in 1:base.trait_impls.count) {
        val entry = base.trait_impls.items[i];
        result = library.add_descriptor(result, library.Descriptor("trait_impl", entry.text, entry.tag, 0, 0,
            new Array[Int](0), new Array[String](0), new Array[Int](0), new Array[Int](0), 0));
    }
    for (i in 0:base.methods.count) {
        val entry = base.methods.items[i];
        if (i > 0 and 2 <= entry.children.length()) {
            val method = checked.tree.nodes[entry.children[0]];
            val params = checked.tree.nodes[method.children[0]].children;
            val count = params.length() - 1;
            val ptypes = new Array[Int](count, 0);
            for (j in 0:count) { ptypes[j] = resolve_type(checked.tree, checked.tree.nodes[params[j+1]].children[1], types); }
            result = library.add_descriptor(result, library.Descriptor("method", method.text, entry.tag, resolve_type(checked.tree, method.children[1], types), count,
                ptypes, [method.text], [resolve_type(checked.tree, method.children[1], types)], [count], 0));
        }
    }
    return result;
}

def build_library(modules : Array[interface_cache.ModuleInterface], checked : checker.CheckResult, base : codegen_cache.GeneratorBase) : library.Library {
    val ctor_owners = support.table();
    for (i in 0:checked.tree.nodes[checked.tree.root].children.length()) {
        val node = checked.tree.nodes[checked.tree.nodes[checked.tree.root].children[i]];
        if (node.tag == "SVariantDef") {
            val ctors = checked.tree.nodes[node.children[1]].children;
            for (j in 0:ctors.length()) { ctor_owners.put(checked.tree.nodes[ctors[j]].text, node.text); }
        }
    }
    var result = library.Library("cache-v5", "", checked.types,
        new Array[library.Symbol](0, library.Symbol("", "", "", 0, 0, 0, 0)),
        new Array[library.Descriptor](0, library.Descriptor("", "", "", 0, 0, new Array[Int](0), new Array[String](0), new Array[Int](0), new Array[Int](0), 0)));
    for (i in 0:modules.length()) {
        val item = modules[i];
        val tables = [item.expr_exports, item.type_exports, item.ctor_exports];
        val kinds = ["function", "type", "constructor"];
        for (j in 0:tables.length()) {
            val table = tables[j];
            for (k in 0:table.count) {
                val name = table.values[k];
                val binding = checked.base.globals.find(name);
                var typ = -1;
                if (0 <= binding) { typ = checked.base.globals.items[binding].typ; }
                var slot = -1; var code = -1;
                val env_id = base.names.get(name);
                if (0 <= env_id) {
                    slot = base.bindings.items[env_id].children[0];
                    if (0 <= slot and slot + 1 < base.image.globals.count) { code = base.image.globals.items[slot+1].children[2]; }
                }
                var kind = kinds[j]; var flags = 0;
                if (j == 0 and 0 <= binding) {
                    val checked_binding = checked.base.globals.items[binding];
                    if (not checked_binding.named_function) { kind = "value"; }
                    if (checked_binding.mutable) { flags = 1; }
                }
                var arity = -1; if (kind == "function") { arity = base.arities.get(name); }
                var owner_name = item.name;
                if (kinds[j] == "constructor") { val found_owner = ctor_owners.get(name); if (found_owner != "") { owner_name = found_owner; } }
                val descriptor = library.Descriptor(kind, name, owner_name, typ, arity, new Array[Int](0), new Array[String](0), new Array[Int](0), new Array[Int](0), flags);
                val offset = result.descriptors.length();
                result = library.add_descriptor(result, descriptor);
                result = library.add(result, library.Symbol(item.name, name, kind, typ, offset, slot, code));
            }
        }
    }
    val shapes = add_shape_descriptors(modules, checked, type_map(checked));
    var merged = result;
    for (i in 0:shapes.descriptors.length()) { merged = library.add_descriptor(merged, shapes.descriptors[i]); }
    for (i in 1:base.methods.count) {
        val entry = base.methods.items[i];
        if (2 <= entry.children.length()) {
            merged = library.add(merged, library.Symbol(entry.tag, entry.text, "method", 0, -1, -1, entry.children[0]));
        }
    }
    return merged;
}

def empty_stubs() : stub_cache.CachedStubs {
    return stub_cache.CachedStubs(false, new Array[ast.Node](0, ast.Node("", "", new Array[Int](0))), 0, new Array[Int](0));
}
def write_snapshot(directory : String, snapshot : Snapshot, inputs : String) : Unit {
    fs.create_directories(directory);
    # When the binary library is available, consumers use its metadata and never
    # consult the declaration stub arena. Avoid serializing a large tree that
    # costs more to deserialize than the source typecheck it replaces.
    if (snapshot.cached_library.ok) { fs.write_text(support.concat(directory, "stubs"), stub_cache.serialize(empty_stubs())); }
    else { fs.write_text(support.concat(directory, "stubs"), stub_cache.serialize(snapshot.stubs)); }
    fs.write_text(support.concat(directory, "iface"), interface_cache.serialize(snapshot.interfaces.modules));
    fs.write_text(support.concat(directory, "base"), codegen_cache.serialize(snapshot.base.base));
    fs.write_text(support.concat(directory, "library"), library.serialize(snapshot.cached_library.library));
    # Publish the fingerprint after all artifacts have been written.
    fs.write_text(support.concat(directory, "inputs"), inputs);
}
def load(directory : String) : Snapshot {
    if (not fs.exists(support.concat(directory, "library"))) { return empty_snapshot(); }
    val cached_library = library.deserialize(fs.read_text(support.concat(directory, "library")));
    if (cached_library.ok and cached_library.library.source_hash == fingerprint.digest(fs.read_text(support.concat(directory, "inputs")))) {
        var stamp = debug.clock_ms();
        val interfaces = interface_cache.deserialize(fs.read_text(support.concat(directory, "iface")));
        debug.mark("load iface " + ("%d" % (debug.clock_ms()-stamp,)) + "ms");
        stamp = debug.clock_ms();
        val base = codegen_cache.deserialize(fs.read_text(support.concat(directory, "base")));
        debug.mark("load base " + ("%d" % (debug.clock_ms()-stamp,)) + "ms");
        if (interfaces.ok and base.ok) { return Snapshot(true, empty_stubs(), interfaces, base, cached_library); }
    }
    if (not fs.exists(support.concat(directory, "stubs"))) { return empty_snapshot(); }
    var stamp = debug.clock_ms();
    val stubs = stub_cache.deserialize(fs.read_text(support.concat(directory, "stubs")));
    debug.mark("load stubs " + ("%d" % (debug.clock_ms()-stamp,)) + "ms");
    stamp = debug.clock_ms();
    val interfaces = interface_cache.deserialize(fs.read_text(support.concat(directory, "iface")));
    debug.mark("load iface " + ("%d" % (debug.clock_ms()-stamp,)) + "ms");
    stamp = debug.clock_ms();
    val base = codegen_cache.deserialize(fs.read_text(support.concat(directory, "base")));
    debug.mark("load base " + ("%d" % (debug.clock_ms()-stamp,)) + "ms");
    if (not stubs.ok or not interfaces.ok or not base.ok or not cached_library.ok) { return empty_snapshot(); }
    if (cached_library.library.source_hash != fingerprint.digest(fs.read_text(support.concat(directory, "inputs")))) { return empty_snapshot(); }
    return Snapshot(true, stubs, interfaces, base, cached_library);
}

export def get(roots : Array[String], requested : Array[String]) : Snapshot {
    val root = find_root(roots);
    if (root == "" or producer() == "") { return empty_snapshot(); }
    val key = cache_key(roots, root, requested);
    val cache = cache_directory();
    if (cache == "") { return empty_snapshot(); }
    val directory = cache + "/stdlib-" + key;
    if (valid_inputs(directory, key)) {
        val cached = load(directory);
        if (cached.ok) { debug.mark("stdlib cache hit"); return cached; }
    }
    debug.mark("stdlib cache miss");
    val modules = strings(); val files = strings();
    for (i in 0:requested.length()) {
        val name = requested[i];
        # std.task now contains generic entry points and intrinsic bodies. The
        # binary library snapshot cannot preserve those generic bodies yet, so
        # keep this module in source form while the rest of the stdlib is cached.
        if (name == "std.task") { continue; }
        if (fs.exists(support.concat(root, module_path(name) + ".ms"))) { push(modules, name); }
    }
    var source = "module stdlib_snapshot;\n";
    for (i in 0:modules.count) {
        source = source + "import " + modules.items[i] + " as __c" + ("%d" % (i,)) + ";\n";
    }
    val temporary = fs.temporary_directory();
    val path = support.concat(temporary, "/stdlib_snapshot.ms");
    fs.write_text(path, source);
    val linked = linker.link("file", path, roots);
        if (linked.tree.error != "") { return empty_snapshot(); }
    # Binary-library stubs erase generic bodies and their private lexical
    # dependencies. Tensor templates must remain source until that ABI carries
    # specialization bodies; fall back instead of publishing an incomplete library.
    val declarations = linked.tree.nodes[linked.tree.root].children;
    for (i in 0:declarations.length()) {
        if (linked.tree.nodes[declarations[i]].tag == "SGenericDef" and tensor.template(linked.tree.nodes, declarations[i])) {
            debug.mark("Tensor templates use source compilation"); return empty_snapshot();
        }
    }
    val checked = checker.check(linked.tree);
    if (checked.error != "") { return empty_snapshot(); }
    val captured = codegen.capture_base(checked);
    if (captured.result.error != "") { return empty_snapshot(); }
    val stubs = stub_cache.prune_exports(linked.tree, linked.modules);
    val base = codegen_cache.remap(captured.base, stubs.map);
    val inputs = fingerprint.manifest(linked.inputs, key);
    val built_library = build_library(linked.modules, checked, base);
    val stamped_library = library.Library(built_library.abi, fingerprint.digest(inputs), built_library.types, built_library.symbols, built_library.descriptors);
    val snapshot = Snapshot(true, stubs, interface_cache.CachedModules(true, linked.modules), codegen_cache.CachedGenerator(true, base), library.CachedLibrary(true, stamped_library));
    write_snapshot(directory, snapshot, inputs);
    return snapshot;
}


export def metadata_for(value : library.Library) : metadata_ast.Metadata { return metadata_ast.build(value); }

export def generator_base_from_library(value : library.Library, meta : metadata_ast.Metadata, image : bc.Image, fallback : codegen_cache.GeneratorBase) : codegen_cache.GeneratorBase {
    val names = typesupport.table(); val bindings = ast.arena(); val arities = typesupport.table(); val sources = typesupport.table();
    for (i in 0:value.symbols.length()) {
        val symbol = value.symbols[i];
        if (0 <= symbol.global_slot and (symbol.kind == "function" or symbol.kind == "value" or symbol.kind == "init")) {
            names.put(symbol.name, bindings.node("global", symbol.name, [symbol.global_slot, symbol.type_id]));
            var arity = -1;
            if (symbol.kind == "function" and 0 <= symbol.declaration_offset and symbol.declaration_offset < value.descriptors.length()) { arity = value.descriptors[symbol.declaration_offset].parameter_count; }
            arities.put(symbol.name, arity); sources.put(symbol.name, -1);
        }
    }
    # Initialization also owns private globals used by the compiled methods.
    val init = fallback.names.get("__stdlib_init");
    if (0 <= init) {
        names.put("__stdlib_init", bindings.node("global", "__stdlib_init", fallback.bindings.items[init].children));
        arities.put("__stdlib_init", 0); sources.put("__stdlib_init", -1);
    }
    return codegen_cache.GeneratorBase(image, names, bindings, arities, sources, meta.records, meta.variants, fallback.constructors, typesupport.table(), meta.methods, fallback.runtime_types, fallback.lambda_id);
}

export def get_library(roots : Array[String], requested : Array[String]) : library.CachedLibrary {
    val directory = validated_directory(roots, requested);
    if (directory == "") { return library.CachedLibrary(false, library.empty()); }
    val result = library.deserialize(fs.read_text(support.concat(directory, "library")));
    if (not result.ok) { return result; }
    if (result.library.source_hash != fingerprint.digest(fs.read_text(support.concat(directory, "inputs")))) { return library.CachedLibrary(false, library.empty()); }
    return result;
}


export def get_fast(roots : Array[String], requested : Array[String]) : Snapshot {
    val directory = validated_directory(roots, requested); if (directory == "") { return empty_snapshot(); }
    val interfaces = interface_cache.deserialize(fs.read_text(support.concat(directory, "iface")));
    val base = codegen_cache.deserialize(fs.read_text(support.concat(directory, "base")));
    val cached_library = get_library(roots, requested);
    if (not interfaces.ok or not base.ok or not cached_library.ok) { return empty_snapshot(); }
    return Snapshot(true, stub_cache.CachedStubs(false, new Array[ast.Node](0, ast.Node("", "", new Array[Int](0))), 0, new Array[Int](0)), interfaces, base, cached_library);
}
