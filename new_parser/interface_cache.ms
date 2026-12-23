module new_parser.interface_cache;

# Serializable module interfaces used to link a user module without loading
# stdlib sources. Interfaces contain only names, export maps and subscriptable
# sets; function bodies and expression ASTs are not part of this format.

import new_parser.cache_format as cache;
import new_parser.link_support as support;

val MODULE_MAGIC : String = "MLMI";
val MODULE_VERSION : Int = 1;
val MAX_MODULES : Int = 100000;

export record ModuleInterface {
    name : String,
    exprs : support.Table,
    types : support.Table,
    ctors : support.Table,
    expr_exports : support.Table,
    type_exports : support.Table,
    ctor_exports : support.Table,
    subscriptables : Array[String],
    exported_subscriptables : Array[String]
}

export record CachedModules {
    ok : Bool,
    modules : Array[ModuleInterface]
}

export def empty_module_interface() : ModuleInterface {
    return ModuleInterface("", support.table(), support.table(), support.table(),
        support.table(), support.table(), support.table(),
        new Array[String](0), new Array[String](0));
}

def write_table(output : cache.Builder, value : support.Table) : Unit {
    output.u64(value.count);
    for (i in 0:value.count) {
        output.text(value.keys[i]); output.text(value.values[i]);
    }
}

def read_table(input : cache.Reader) : support.Table {
    val count = input.u64();
    if (not input.ok or count < 0 or 1000000 < count) {
        input.ok = false;
        return support.table();
    }
    val keys = new Array[String](count, "");
    val values = new Array[String](count, "");
    for (i in 0:count) { keys[i] = input.text_value(); values[i] = input.text_value(); }
    return support.Table(keys, values, count);
}

def empty_modules() : Array[ModuleInterface] {
    return new Array[ModuleInterface](0, empty_module_interface());
}

def write_strings(output : cache.Builder, values : Array[String]) : Unit {
    output.u64(values.length());
    for (i in 0:values.length()) { output.text(values[i]); }
}

def read_strings(input : cache.Reader) : Array[String] {
    val count = input.u64();
    if (not input.ok or count < 0 or 1000000 < count) {
        input.ok = false;
        return new Array[String](0);
    }
    val values = new Array[String](count, "");
    for (i in 0:count) { values[i] = input.text_value(); }
    return values;
}

export def materialize(modules : Array[ModuleInterface], count : Int) : Array[ModuleInterface] {
    val result = new Array[ModuleInterface](count, empty_module_interface());
    for (i in 0:count) { result[i] = modules[i]; }
    return result;
}

export def serialize(modules : Array[ModuleInterface]) : String {
    val output = cache.builder();
    output.append(MODULE_MAGIC); output.u32(MODULE_VERSION);
    output.u64(modules.length());
    for (i in 0:modules.length()) {
        val item = modules[i];
        output.text(item.name);
        write_table(output, item.exprs);
        write_table(output, item.types);
        write_table(output, item.ctors);
        write_table(output, item.expr_exports);
        write_table(output, item.type_exports);
        write_table(output, item.ctor_exports);
        write_strings(output, item.subscriptables);
        write_strings(output, item.exported_subscriptables);
    }
    return output.bytes();
}

export def deserialize(data : String) : CachedModules {
    val input = cache.reader(data);
    if (input.take(4) != MODULE_MAGIC or input.u32() != MODULE_VERSION) {
        return CachedModules(false, empty_modules());
    }
    val count = input.u64();
    if (not input.ok or count < 0 or MAX_MODULES < count) {
        return CachedModules(false, empty_modules());
    }
    val modules = new Array[ModuleInterface](count, empty_module_interface());
    for (i in 0:count) {
        val name = input.text_value();
        val exprs = read_table(input);
        val types = read_table(input);
        val ctors = read_table(input);
        val expr_exports = read_table(input);
        val type_exports = read_table(input);
        val ctor_exports = read_table(input);
        val subscriptables = read_strings(input);
        val exported_subscriptables = read_strings(input);
        if (not input.ok) { return CachedModules(false, empty_modules()); }
        modules[i] = ModuleInterface(name, exprs, types, ctors, expr_exports, type_exports,
            ctor_exports, subscriptables, exported_subscriptables);
    }
    if (not input.ok or not input.at_end()) {
        return CachedModules(false, empty_modules());
    }
    return CachedModules(true, modules);
}
