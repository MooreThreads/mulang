module new_compiler.structural;

# Structural codegen/checker metadata derived from a fixed library artifact.
# No AST nodes or declaration node indices are stored here.

import new_parser.library as library;

export record RecordInfo {
    name : String,
    field_names : Array[String],
    field_types : Array[Int]
}

export record ConstructorInfo {
    name : String,
    owner : String,
    field_names : Array[String],
    field_types : Array[Int]
}

export record MethodInfo {
    owner : String,
    name : String,
    code_id : Int,
    arity : Int,
    result_type : Int,
    parameter_types : Array[Int]
}

export record TraitInfo {
    name : String,
    type_id : Int,
    method_names : Array[String],
    method_arities : Array[Int],
    method_results : Array[Int]
}

export record TraitImplInfo {
    trait_name : String,
    trait_type_id : Int,
    owner_name : String,
    owner_type_id : Int
}

export record Structural {
    records : Array[RecordInfo],
    constructors : Array[ConstructorInfo],
    methods : Array[MethodInfo],
    traits : Array[TraitInfo],
    trait_impls : Array[TraitImplInfo]
}

export def empty() : Structural {
    return Structural(new Array[RecordInfo](0, RecordInfo("", new Array[String](0, ""), new Array[Int](0, 0))),
        new Array[ConstructorInfo](0, ConstructorInfo("", "", new Array[String](0, ""), new Array[Int](0, 0))),
        new Array[MethodInfo](0, MethodInfo("", "", -1, 0, 0, new Array[Int](0, 0))),
        new Array[TraitInfo](0, TraitInfo("", 0, new Array[String](0, ""), new Array[Int](0, 0), new Array[Int](0, 0))),
        new Array[TraitImplInfo](0, TraitImplInfo("", 0, "", 0)));
}

def append_record(values : Array[RecordInfo], value : RecordInfo) : Array[RecordInfo] {
    val result = new Array[RecordInfo](values.length() + 1, value);
    for (i in 0:values.length()) { result[i] = values[i]; }
    result[values.length()] = value; return result;
}
def append_constructor(values : Array[ConstructorInfo], value : ConstructorInfo) : Array[ConstructorInfo] {
    val result = new Array[ConstructorInfo](values.length() + 1, value);
    for (i in 0:values.length()) { result[i] = values[i]; }
    result[values.length()] = value; return result;
}
def append_method(values : Array[MethodInfo], value : MethodInfo) : Array[MethodInfo] {
    val result = new Array[MethodInfo](values.length() + 1, value);
    for (i in 0:values.length()) { result[i] = values[i]; }
    result[values.length()] = value; return result;
}
def append_trait(values : Array[TraitInfo], value : TraitInfo) : Array[TraitInfo] {
    val result = new Array[TraitInfo](values.length() + 1, value);
    for (i in 0:values.length()) { result[i] = values[i]; }
    result[values.length()] = value; return result;
}
def append_impl(values : Array[TraitImplInfo], value : TraitImplInfo) : Array[TraitImplInfo] {
    val result = new Array[TraitImplInfo](values.length() + 1, value);
    for (i in 0:values.length()) { result[i] = values[i]; }
    result[values.length()] = value; return result;
}

export def from_library(value : library.Library) : Structural {
    var result = empty();
    for (i in 0:value.descriptors.length()) {
        val descriptor = value.descriptors[i];
        if (descriptor.kind == "record") {
            result = Structural(append_record(result.records, RecordInfo(descriptor.name, descriptor.member_names, descriptor.member_types)),
                result.constructors, result.methods, result.traits, result.trait_impls);
        }
        if (descriptor.kind == "constructor") {
            result = Structural(result.records,
                append_constructor(result.constructors, ConstructorInfo(descriptor.name, descriptor.owner, descriptor.member_names, descriptor.member_types)),
                result.methods, result.traits, result.trait_impls);
        }
        if (descriptor.kind == "method") {
            var code = -1;
            for (j in 0:value.symbols.length()) {
                val symbol = value.symbols[j];
                if (symbol.kind == "method" and symbol.module_name == descriptor.owner and symbol.name == descriptor.name) { code = symbol.code_id; }
            }
            result = Structural(result.records, result.constructors,
                append_method(result.methods, MethodInfo(descriptor.owner, descriptor.name, code,
                    descriptor.parameter_count, descriptor.type_id, descriptor.field_types)),
                result.traits, result.trait_impls);
        }
        if (descriptor.kind == "trait") {
            result = Structural(result.records, result.constructors, result.methods,
                append_trait(result.traits, TraitInfo(descriptor.name, descriptor.type_id,
                    descriptor.member_names, descriptor.member_arities, descriptor.member_types)),
                result.trait_impls);
        }
        if (descriptor.kind == "trait_impl") {
            result = Structural(result.records, result.constructors, result.methods, result.traits,
                append_impl(result.trait_impls, TraitImplInfo(descriptor.owner, descriptor.type_id, descriptor.name, 0)));
        }
    }
    return result;
}
