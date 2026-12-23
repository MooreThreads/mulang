module new_parser.checker_cache;

# Serialized checker state for imported modules. This stores types, global
# bindings, function signatures and record/variant/trait/method metadata; it
# never stores expression ASTs.

import new_parser.ast as ast;
import new_parser.cache_format as cache;
import new_parser.typechecker as checker;
import new_parser.type_support as support;

val CHECKER_MAGIC : String = "MLCK";
val CHECKER_VERSION : Int = 1;
val MAX_ITEMS : Int = 4000000;

export record CachedBase {
    ok : Bool,
    base : checker.CheckerBase
}

def empty_function() : checker.Function {
    return checker.Function("", new Array[Int](0), -1, -1, false, false);
}

def empty_base() : checker.CheckerBase {
    return checker.CheckerBase(ast.arena(), support.bindings(), new Array[checker.Function](0, empty_function()),
        0, support.table(), support.table(), ast.arena(), ast.arena(),
        support.table(), ast.arena(), support.table(), support.table());
}

def flag(value : Bool) : Int {
    if (value) { return 1; }
    return 0;
}

def write_ints(output : cache.Builder, values : Array[Int]) : Unit {
    output.u64(values.length());
    for (i in 0:values.length()) { output.u64(values[i]); }
}

def read_ints(input : cache.Reader) : Array[Int] {
    val count = input.u64();
    if (not input.ok or count < 0 or MAX_ITEMS < count) {
        input.ok = false; return new Array[Int](0, 0);
    }
    val values = new Array[Int](count, 0);
    for (i in 0:count) { values[i] = input.u64(); }
    return values;
}

def write_bindings(output : cache.Builder, value : support.Bindings) : Unit {
    output.u64(value.count);
    for (i in 0:value.count) {
        val item = value.items[i];
        output.text(item.name); output.u64(item.typ);
        output.u64(flag(item.mutable));
        output.u64(flag(item.initialized));
        output.u64(flag(item.named_function));
    }
}

def read_bindings(input : cache.Reader) : support.Bindings {
    val count = input.u64();
    if (not input.ok or count < 0 or MAX_ITEMS < count) {
        input.ok = false; return support.bindings();
    }
    val result = support.bindings();
    for (i in 0:count) {
        val name = input.text_value(); val typ = input.u64();
        val mutable = input.u64() != 0; val initialized = input.u64() != 0;
        val named_function = input.u64() != 0;
        result.put(support.Binding(name, typ, mutable, initialized, named_function));
    }
    return result;
}

export def serialize(base : checker.CheckerBase) : String {
    val output = cache.builder();
    output.append(CHECKER_MAGIC); output.u32(CHECKER_VERSION);
    cache.write_arena(output, base.types);
    write_bindings(output, base.globals);
    output.u64(base.function_count);
    for (i in 0:base.function_count) {
        val fn = base.functions[i];
        output.text(fn.name); write_ints(output, fn.params);
        output.u64(fn.declared); output.u64(fn.result);
        output.u64(flag(fn.has_return));
        output.u64(flag(fn.checking));
    }
    cache.write_table(output, base.records);
    cache.write_table(output, base.variants);
    cache.write_arena(output, base.constructors);
    cache.write_arena(output, base.methods);
    cache.write_table(output, base.traits);
    cache.write_arena(output, base.trait_impls);
    cache.write_table(output, base.generic_funcs);
    cache.write_table(output, base.method_ids);
    return output.bytes();
}

export def deserialize(data : String) : CachedBase {
    val input = cache.reader(data);
    if (input.take(4) != CHECKER_MAGIC or input.u32() != CHECKER_VERSION) {
        return CachedBase(false, empty_base());
    }
    val types = cache.read_arena(input);
    val globals = read_bindings(input);
    val function_count = input.u64();
    if (not input.ok or function_count < 0 or MAX_ITEMS < function_count) {
        return CachedBase(false, empty_base());
    }
    val empty = empty_function();
    val functions = new Array[checker.Function](function_count + 8, empty);
    for (i in 0:function_count) {
        val name = input.text_value(); val params = read_ints(input);
        val declared = input.u64(); val result = input.u64();
        val has_return = input.u64() != 0; val checking = input.u64() != 0;
        functions[i] = checker.Function(name, params, declared, result, has_return, checking);
    }
    val records = cache.read_table(input);
    val variants = cache.read_table(input);
    val constructors = cache.read_arena(input);
    val methods = cache.read_arena(input);
    val traits = cache.read_table(input);
    val trait_impls = cache.read_arena(input);
    val generic_funcs = cache.read_table(input);
    val method_ids = cache.read_table(input);
    if (not input.ok or not input.at_end()) {
        return CachedBase(false, empty_base());
    }
    return CachedBase(true, checker.CheckerBase(types, globals, functions, function_count,
        records, variants, constructors, methods, traits, trait_impls, generic_funcs, method_ids));
}
