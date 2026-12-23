module new_parser.library;

# Fixed library artifact for precompiled stdlib modules. The symbol table is
# independent of any user import set; descriptor and code sections can be
# appended using the same section framing.

import new_parser.ast as ast;
import new_parser.cache_format as cache;
import std.string as str;

val LIBRARY_MAGIC : String = "MLLIB";
val LIBRARY_VERSION : Int = 1;

export record Symbol {
    module_name : String,
    name : String,
    kind : String,
    type_id : Int,
    declaration_offset : Int,
    global_slot : Int,
    code_id : Int
}

export record Descriptor {
    kind : String,
    name : String,
    owner : String,
    type_id : Int,
    parameter_count : Int,
    field_types : Array[Int],
    member_names : Array[String],
    member_types : Array[Int],
    member_arities : Array[Int],
    flags : Int
}

export record Library {
    abi : String,
    source_hash : String,
    types : ast.Arena,
    symbols : Array[Symbol],
    descriptors : Array[Descriptor]
}

export def empty() : Library {
    return Library("", "", ast.arena(), new Array[Symbol](0, Symbol("", "", "", 0, 0, 0, 0)),
        new Array[Descriptor](0, Descriptor("", "", "", 0, 0, new Array[Int](0), new Array[String](0), new Array[Int](0), new Array[Int](0), 0)));
}

def append(var values : Array[Symbol], value : Symbol) : Array[Symbol] {
    val result = new Array[Symbol](values.length() + 1, value);
    for (i in 0:values.length()) { result[i] = values[i]; }
    result[values.length()] = value;
    return result;
}

export def add(library : Library, symbol : Symbol) : Library {
    return Library(library.abi, library.source_hash, library.types, append(library.symbols, symbol), library.descriptors);
}

def append_descriptor(var values : Array[Descriptor], value : Descriptor) : Array[Descriptor] {
    val result = new Array[Descriptor](values.length() + 1, value);
    for (i in 0:values.length()) { result[i] = values[i]; }
    result[values.length()] = value;
    return result;
}

export def add_descriptor(library : Library, descriptor : Descriptor) : Library {
    return Library(library.abi, library.source_hash, library.types, library.symbols, append_descriptor(library.descriptors, descriptor));
}

def find_in(symbols : Array[Symbol], module_name : String, name : String) : Int {
    for (i in 0:symbols.length()) {
        val symbol = symbols[i];
        if (symbol.module_name == module_name and symbol.name == name) { return i; }
    }
    return -1;
}

export def find(library : Library, module_name : String, name : String) : Int {
    return find_in(library.symbols, module_name, name);
}

export def find_module(library : Library, module_name : String) : Array[Symbol] {
    var count = 0;
    for (i in 0:library.symbols.length()) { if (library.symbols[i].module_name == module_name) { count += 1; } }
    val result = new Array[Symbol](count, Symbol("", "", "", 0, 0, 0, 0));
    var cursor = 0;
    for (i in 0:library.symbols.length()) {
        if (library.symbols[i].module_name == module_name) { result[cursor] = library.symbols[i]; cursor += 1; }
    }
    return result;
}

export def serialize(library : Library) : String {
    val output = cache.builder();
    output.append(LIBRARY_MAGIC); output.u32(LIBRARY_VERSION);
    output.text(library.abi); output.text(library.source_hash);
    cache.write_arena(output, library.types);
    output.u64(library.symbols.length());
    for (i in 0:library.symbols.length()) {
        val symbol = library.symbols[i];
        output.text(symbol.module_name); output.text(symbol.name); output.text(symbol.kind);
        output.u64(symbol.type_id); output.u64(symbol.declaration_offset);
        output.u64(symbol.global_slot); output.u64(symbol.code_id);
    }
    output.u64(library.descriptors.length());
    for (i in 0:library.descriptors.length()) {
        val descriptor = library.descriptors[i];
        output.text(descriptor.kind); output.text(descriptor.name); output.text(descriptor.owner);
        output.u64(descriptor.type_id); output.u64(descriptor.parameter_count);
        output.u64(descriptor.field_types.length());
        for (j in 0:descriptor.field_types.length()) { output.u64(descriptor.field_types[j]); }
        output.u64(descriptor.member_names.length());
        for (j in 0:descriptor.member_names.length()) { output.text(descriptor.member_names[j]); }
        output.u64(descriptor.member_types.length());
        for (j in 0:descriptor.member_types.length()) { output.u64(descriptor.member_types[j]); }
        output.u64(descriptor.member_arities.length());
        for (j in 0:descriptor.member_arities.length()) { output.u64(descriptor.member_arities[j]); }
        output.u64(descriptor.flags);
    }
    return output.bytes();
}

export record CachedLibrary {
    ok : Bool,
    library : Library
}

export def deserialize(data : String) : CachedLibrary {
    val input = cache.reader(data);
    if (input.take(5) != LIBRARY_MAGIC or input.u32() != LIBRARY_VERSION) {
        return CachedLibrary(false, empty());
    }
    val abi = input.text_value(); val source_hash = input.text_value();
    val types = cache.read_arena_unchecked(input);
    val count = input.u64();
    if (not input.ok or count < 0 or 1000000 < count) { return CachedLibrary(false, empty()); }
    var symbols = new Array[Symbol](0, Symbol("", "", "", 0, 0, 0, 0));
    for (i in 0:count) {
        val module_name = input.text_value(); val name = input.text_value(); val kind = input.text_value();
        val type_id = input.u64(); val declaration_offset = input.u64();
        val global_slot = input.u64(); val code_id = input.u64();
        if (not input.ok) { return CachedLibrary(false, empty()); }
        symbols = append(symbols, Symbol(module_name, name, kind, type_id, declaration_offset, global_slot, code_id));
    }
    val descriptor_count = input.u64();
    if (not input.ok or descriptor_count < 0 or 1000000 < descriptor_count) {
        return CachedLibrary(false, empty());
    }
    var descriptors = new Array[Descriptor](0, Descriptor("", "", "", 0, 0, new Array[Int](0), new Array[String](0), new Array[Int](0), new Array[Int](0), 0));
    for (i in 0:descriptor_count) {
        val kind = input.text_value(); val name = input.text_value(); val owner = input.text_value();
        val type_id = input.u64(); val parameter_count = input.u64();
        val field_count = input.u64();
        if (not input.ok or field_count < 0 or 1000000 < field_count) {
            return CachedLibrary(false, empty());
        }
        val fields = new Array[Int](field_count, 0);
        for (j in 0:field_count) { fields[j] = input.u64(); }
        val member_count = input.u64();
        if (not input.ok or member_count < 0 or 1000000 < member_count) {
            return CachedLibrary(false, empty());
        }
        val member_names = new Array[String](member_count, "");
        for (j in 0:member_count) { member_names[j] = input.text_value(); }
        val member_type_count = input.u64();
        if (not input.ok or member_type_count < 0 or 1000000 < member_type_count) {
            return CachedLibrary(false, empty());
        }
        val member_types = new Array[Int](member_type_count, 0);
        for (j in 0:member_type_count) { member_types[j] = input.u64(); }
        val arity_count = input.u64();
        if (not input.ok or arity_count < 0 or 1000000 < arity_count) {
            return CachedLibrary(false, empty());
        }
        val member_arities = new Array[Int](arity_count, 0);
        for (j in 0:arity_count) { member_arities[j] = input.u64(); }
        val flags = input.u64();
        if (not input.ok) { return CachedLibrary(false, empty()); }
        descriptors = append_descriptor(descriptors, Descriptor(kind, name, owner, type_id, parameter_count, fields, member_names, member_types, member_arities, flags));
    }
    if (not input.ok or not input.at_end()) { return CachedLibrary(false, empty()); }
    return CachedLibrary(true, Library(abi, source_hash, types, symbols, descriptors));
}
