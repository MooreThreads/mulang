module new_compiler.codegen_cache;

# Serializable codegen starting state for a precompiled stdlib snapshot.
# AST fragments are intentionally absent: records and methods refer to the
# cached declaration stub tree by index, while executable code lives in Image.

import new_compiler.bytecode as bc;
import new_parser.cache_format as cache;
import new_compiler.image_cache as image_cache;
import new_parser.ast as ast;
import new_parser.type_support as support;

val GENERATOR_MAGIC : String = "MLGN";
val GENERATOR_VERSION : Int = 2;

export record GeneratorBase {
    image : bc.Image,
    names : support.IntTable,
    bindings : ast.Arena,
    arities : support.IntTable,
    sources : support.IntTable,
    records : support.IntTable,
    variants : support.IntTable,
    constructors : support.IntTable,
    aliases : support.IntTable,
    methods : ast.Arena,
    runtime_types : ast.Arena,
    lambda_id : Int
}

export record CachedGenerator {
    ok : Bool,
    base : GeneratorBase
}

export def empty_base() : GeneratorBase {
    return GeneratorBase(bc.image(), support.table(), ast.arena(), support.table(), support.table(),
        support.table(), support.table(), support.table(), support.table(), ast.arena(), ast.arena(), 0);
}

def write_strings(output : cache.Builder, values : Array[String]) : Unit {
    output.u64(values.length());
    for (i in 0:values.length()) { output.text(values[i]); }
}

def read_strings(input : cache.Reader) : Array[String] {
    val count = input.u64();
    if (not input.ok or count < 0 or 1000000 < count) {
        input.ok = false; return new Array[String](0);
    }
    val values = new Array[String](count, "");
    for (i in 0:count) { values[i] = input.text_value(); }
    return values;
}

export def serialize(base : GeneratorBase) : String {
    val output = cache.builder();
    output.append(GENERATOR_MAGIC); output.u32(GENERATOR_VERSION);
    output.text(image_cache.serialize(base.image));
    cache.write_table(output, base.names);
    cache.write_arena(output, base.bindings);
    cache.write_table(output, base.arities);
    cache.write_table(output, base.sources);
    cache.write_table(output, base.records);
    cache.write_table(output, base.variants);
    cache.write_table(output, base.constructors);
    cache.write_table(output, base.aliases);
    cache.write_arena(output, base.methods);
    cache.write_arena(output, base.runtime_types);
    output.u64(base.lambda_id);
    return output.bytes();
}

export def deserialize(data : String) : CachedGenerator {
    val input = cache.reader(data);
    if (input.take(4) != GENERATOR_MAGIC or input.u32() != GENERATOR_VERSION) {
        return CachedGenerator(false, empty_base());
    }
    val cached_image = image_cache.deserialize(input.text_value());
    if (not cached_image.ok) { return CachedGenerator(false, empty_base()); }
    val names = cache.read_table(input);
    val bindings = cache.read_arena_unchecked(input);
    val arities = cache.read_table(input);
    val sources = cache.read_table(input);
    val records = cache.read_table(input);
    val variants = cache.read_table(input);
    val constructors = cache.read_table(input);
    val aliases = cache.read_table(input);
    val methods = cache.read_arena_unchecked(input);
    val runtime_types = cache.read_arena_unchecked(input);
    val lambda_id = input.u64();
    if (not input.ok or not input.at_end()) {
        return CachedGenerator(false, empty_base());
    }
    return CachedGenerator(true, GeneratorBase(cached_image.image, names, bindings, arities, sources,
        records, variants, constructors, aliases, methods, runtime_types, lambda_id));
}


def remap_index(map : Array[Int], index : Int) : Int {
    if (index < 0) { return -1; }
    if (index < map.length() and 0 <= map[index]) { return map[index]; }
    return -1;
}

def remap_table(value : support.IntTable, map : Array[Int]) : support.IntTable {
    val result = support.table();
    for (i in 0:value.count) { result.put(value.keys[i], remap_index(map, value.values[i])); }
    return result;
}

def remap_methods(value : ast.Arena, map : Array[Int]) : ast.Arena {
    val result = ast.arena();
    for (i in 0:value.count) {
        val node = value.items[i];
        if (i > 0 and 1 < node.children.length()) {
            result.node(node.tag, node.text, [node.children[0], remap_index(map, node.children[1])]);
        } else {
            result.node(node.tag, node.text, node.children);
        }
    }
    return result;
}

export def remap(base : GeneratorBase, map : Array[Int]) : GeneratorBase {
    return GeneratorBase(base.image, base.names, base.bindings, base.arities, remap_table(base.sources, map),
        remap_table(base.records, map), remap_table(base.variants, map),
        base.constructors.copy(), remap_table(base.aliases, map),
        remap_methods(base.methods, map), base.runtime_types, base.lambda_id);
}
