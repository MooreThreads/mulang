module new_parser.typechecker;

import new_parser.ast as ast;
import new_parser.tensor_support as tensor;
import new_parser.inference as inference;
from new_parser.ast import Arena;
import new_parser.parser as parser;
import new_parser.library as library;
import new_compiler.metadata_ast as metadata_ast;
import std.debug as debug;
import new_parser.type_support as support;
import std.string as str;
from new_parser.type_support import Binding, Bindings, Scope;

val DEBUG_TIMING : Bool = debug.enabled();
val NO_SUBSTITUTIONS = support.table();

# Canonical type IDs: Unknown=0, Int=1, Float=2, Double=3, Bool=4, String=5, Unit=6.
# Composite types use the same arena representation, independent of syntax nodes.
export record Function {
    name : String,
    params : Array[Int],
    declared : Int,
    var result : Int,
    var has_return : Bool,
    var checking : Bool
}
def empty_function() : Function {
    return Function("", new Array[Int](0), -1, -1, false, false);
}

export record CheckerBase {
    types : Arena,
    globals : Bindings,
    functions : Array[Function],
    function_count : Int,
    records : support.IntTable,
    variants : support.IntTable,
    constructors : Arena,
    methods : Arena,
    traits : support.IntTable,
    trait_impls : Arena,
    generic_funcs : support.IntTable,
    method_ids : support.IntTable
}
export record CheckResult {
    tree : parser.ParseResult,
    types : Arena,
    globals : Bindings,
    expression_types : Array[Int],
    error : String,
    unsupported : Bool,
    base : CheckerBase
}
record Checker {
    tree : parser.ParseResult,
    types : Arena,
    var expression_types : Array[Int],
    template_scopes : Array[Scope],
    var functions : Array[Function],
    var function_count : Int,
    records : support.IntTable,
    variants : support.IntTable,
    constructors : Arena,
    methods : Arena,
    traits : support.IntTable,
    trait_impls : Arena,
    generic_funcs : support.IntTable,
    method_ids : support.IntTable,
    var error : String,
    var unsupported : Bool,
    var checking_method : Bool,
    var method_start : Int,
    var deferred : Array[inference.Deferred],
    var deferred_count : Int,
    var type_links : Array[Int]
}

implement Checker {
    def fail(var self : Self, message : String) : Unit {
        if (self.error == "") { self.error = message; }
    }
    def unavailable(var self : Self, feature : String) : Unit {
        if (self.error == "") { self.error = "Mulang typechecker does not yet support " + feature; self.unsupported = true; }
    }
    def add_function(var self : Self, fn : Function) : Int {
        if (self.function_count == self.functions.length()) {
            val placeholder = empty_function(); val grown = new Array[Function](self.function_count * 2 + 8, placeholder);
            for (i in 0:self.function_count) { grown[i] = self.functions[i]; }
            self.functions = grown;
        }
        val id = self.function_count; self.function_count += 1; self.functions[id] = fn; return id;
    }
    def scope(var self : Self, env : Scope, function_id : Int, loop_depth : Int) : Scope {
        val inner = support.child(env, function_id, loop_depth);
        # Return inference is local to each branch/block, just like variable state.
        for (i in 0:inner.funcs.count) {
            val fn = self.functions[inner.funcs.values[i]];
            inner.funcs.values[i] = self.add_function(Function(fn.name, fn.params, fn.declared,
                fn.result, fn.has_return, fn.checking));
        }
        return inner;
    }
    def merge_function_record(var self : Self, name : String, a : Function, b : Function) : Int {
        var result = a.result;
        if (a.result >= 0 and b.result >= 0 and not self.equivalent(a.result,b.result)) {
            self.fail("Inconsistent return types in function " + name);
        }
        if (result < 0) { result = b.result; }
        return self.add_function(Function(a.name, a.params, a.declared, result,
            a.has_return or b.has_return, a.checking or b.checking));
    }
    def merge_functions(var self : Self, left : Scope, right : Scope) : support.IntTable {
        val funcs = left.funcs.copy();
        var common = 0;
        while (common < left.funcs.count and common < right.funcs.count
            and left.funcs.keys[common] == right.funcs.keys[common]) {
            common = common + 1;
        }
        for (i in 0:common) {
            val a = self.functions[left.funcs.values[i]]; val b = self.functions[right.funcs.values[i]];
            funcs.values[i] = self.merge_function_record(left.funcs.keys[i], a, b);
        }
        for (i in common:right.funcs.count) {
            val name = right.funcs.keys[i]; val id = funcs.get(name);
            if (id < 0) { funcs.put(name, right.funcs.values[i]); }
            else {
                val a = self.functions[id]; val b = self.functions[right.funcs.values[i]];
                funcs.put(name, self.merge_function_record(name, a, b));
            }
        }
        return funcs;
    }
    def enum_name(self : Self, name : String) : Bool {
        val id = self.variants.get(name);
        return id >= 0 and self.tree.nodes[id].tag == "SEnumDef";
    }
    def enum_owner(self : Self, name : String) : String {
        val ctor = self.find_constructor(name);
        if (ctor >= 0 and self.enum_name(self.constructors.items[ctor].tag)) { return self.constructors.items[ctor].tag; }
        return "";
    }
    def new_relation(self : Self, typ : Int) : Bool {
        val node = self.types.items[typ];
        if (node.tag == "Union" or node.tag == "Enum" or node.tag == "EnumCase" or node.tag == "Tensor") { return true; }
        for (i in 0:node.children.length()) { if (self.new_relation(node.children[i])) { return true; } }
        return false;
    }
    def component_same(var self : Self, left : Int, right : Int) : Bool {
        if (self.new_relation(left) or self.new_relation(right)) { return self.equivalent(left, right); }
        return self.same(left, right);
    }
    # Union inclusion never performs trait adaptation or container covariance.
    def union_member(var self : Self, actual : Int, expected : Int) : Bool {
        if (self.equivalent(actual, expected)) { return true; }
        val a = self.types.items[actual]; val b = self.types.items[expected];
        if (a.tag == "Union") {
            for (i in 0:a.children.length()) { if (not self.union_member(a.children[i], expected)) { return false; } }
            return true;
        }
        if (a.tag == "Enum" and b.tag == "Union") {
            val definition = self.tree.nodes[self.variants.get(a.text)];
            val cases = self.tree.nodes[definition.children[1]].children;
            for (i in 0:cases.length()) {
                val exact = self.nominal_type("EnumCase", self.tree.nodes[cases[i]].text);
                if (not self.union_member(exact, expected)) { return false; }
            }
            return true;
        }
        if (b.tag == "Union") {
            for (i in 0:b.children.length()) { if (self.union_member(actual, b.children[i])) { return true; } }
            return false;
        }
        return a.tag == "EnumCase" and b.tag == "Enum" and self.enum_owner(a.text) == b.text;
    }
    def union_values(var self : Self, values : ast.Nodes, typ : Int) : Unit {
        val node = self.types.items[typ];
        if (node.tag == "Union") {
            for (i in 0:node.children.length()) { self.union_values(values, node.children[i]); }
        } else {
            for (i in 0:values.count) { if (self.equivalent(values.items[i], typ)) { return unit; } }
            values.push(typ);
        }
    }
    def integer_text(var self : Self, text : String) : Int {
        var value = 0; var start = 0; var sign = 1;
        if (str.starts_with(text, "-")) { start = 1; sign = -1; }
        for (i in start:str.length(text)) {
            val digit = str.byte_at(text, i) - 48;
            if (digit < 0 or digit > 9 or value > 922337203685477580 or (value == 922337203685477580 and digit > 7)) { self.fail("Tensor dimension is outside Int range"); return 0; }
            value = value * 10 + digit;
        }
        return value * sign;
    }
    def tensor_template(self : Self, index : Int) : Bool { return tensor.template(self.tree.nodes, index); }
    def tensor_type(var self : Self, arguments : Array[Int], symbolic : Bool) : Int {
        if (arguments.length() == 0) { self.fail("Tensor requires a dtype case type"); return 0; }
        val dtype = self.types.items[arguments[0]];
        var valid = dtype.tag == "EnumCase" and tensor.scalar(dtype.text) != 0 and self.enum_owner(dtype.text) == "__mod_std__tensor__DType";
        if (symbolic and dtype.tag == "TypeParam") { valid = true; }
        if (not valid) { self.fail("Tensor dtype must be a concrete std.tensor.DType case type"); return 0; }
        val values = new Array[Int](arguments.length()); values[0] = arguments[0];
        for (i in 1:arguments.length()) {
            values[i] = arguments[i];
            if (values[i] == 0) { values[i] = self.intern("DynDim", new Array[Int](0)); }
            val dim = self.types.items[values[i]];
            if (dim.tag == "ConstInt") {
                if (self.integer_text(dim.text) < 0) { self.fail("Tensor dimensions must be nonnegative"); }
            } else {
                if (dim.tag != "DynDim" and not (symbolic and (dim.tag == "ConstParam" or dim.tag == "ConstPack"))) { self.fail("Tensor dimensions must be Int constants or _"); }
            }
        }
        return self.intern("Tensor", values);
    }
    def tensor_method(var self : Self, owner : Int, name : String) : Int {
        val typ = self.types.items[owner]; val arguments = typ.children;
        val scalar = tensor.scalar(self.types.items[arguments[0]].text);
        if (scalar == 0) { self.fail("Tensor element access requires an instantiated dtype"); return 0; }
        for (i in 1:arguments.length()) { if (self.types.items[arguments[i]].tag == "ConstPack") { self.fail("Tensor method requires a known rank"); return 0; } }
        if (name == "get" or name == "set") {
            var count = arguments.length() - 1; if (name == "set") { count += 1; }
            val inputs = new Array[Int](count, 1); var result = scalar;
            if (name == "set") { inputs[count-1] = scalar; result = 6; }
            return self.function_type(inputs, result);
        }
        if (name == "rank" or name == "size") { return self.function_type(new Array[Int](0), 1); }
        if (name == "shape") { return self.function_type(new Array[Int](0), self.intern("Array", [1])); }
        if (name == "dtype") { return self.function_type(new Array[Int](0), self.nominal_type("Enum", "__mod_std__tensor__DType")); }
        if (name == "clone") { return self.function_type(new Array[Int](0), owner); }
        if (name == "sum" or name == "mean") {
            if (scalar != 2 and scalar != 3) { self.fail("Tensor reduction requires F32 or F64"); return 0; }
            return self.function_type(new Array[Int](0),self.intern("Tensor",[arguments[0]]));
        }
        if (name == "cross_entropy_tensor") {
            if (scalar != 2 and scalar != 3 or arguments.length() != 3) { self.fail("Tensor cross_entropy_tensor requires a rank 2 F32/F64 Tensor"); return 0; }
            val f64 = self.nominal_type("EnumCase","__mod_std__tensor__F64");
            return self.function_type([self.intern("Array",[1])],self.intern("Tensor",[f64]));
        }
        if (name == "to_array") { return self.function_type(new Array[Int](0), self.intern("Array", [scalar])); }
        if (name == "transpose") {
            val reversed = new Array[Int](arguments.length()); reversed[0] = arguments[0];
            for (i in 1:arguments.length()) { reversed[i] = arguments[arguments.length()-i]; }
            return self.function_type(new Array[Int](0), self.intern("Tensor", reversed));
        }
        val dynamic = self.intern("DynDim", new Array[Int](0));
        val matrix = self.intern("Tensor", [arguments[0], dynamic, dynamic]);
        val vector = self.intern("Tensor", [arguments[0], dynamic]);
        val flexible = new Array[Int](arguments.length(), dynamic); flexible[0] = arguments[0];
        val same_rank = self.intern("Tensor", flexible);
        if (name == "slice_rows" or name == "gather_rows" or name == "set_row") {
            if (arguments.length() != 3) { self.fail("Tensor row operation requires rank 2"); return 0; }
            val rows = self.intern("Tensor", [arguments[0], dynamic, arguments[2]]);
            if (name == "slice_rows") { return self.function_type([1, 1], rows); }
            if (name == "gather_rows") { return self.function_type([self.intern("Array", [1])], rows); }
            return self.function_type([1, self.intern("Array", [scalar])], 6);
        }
        if (name == "matmul" or name == "add_bias" or name == "sum_rows" or name == "sigmoid" or name == "sigmoid_backward" or name == "softmax" or name == "cross_entropy" or name == "softmax_gradient" or name == "correct_count" or name == "sgd_step" or name == "fill_uniform" or name == "fill_normal") {
            if (scalar != 2 and scalar != 3) { self.fail("Tensor numeric operation requires F32 or F64"); return 0; }
            if (name == "sigmoid") { return self.function_type(new Array[Int](0), owner); }
            if (name == "sigmoid_backward") { return self.function_type([same_rank], owner); }
            if (name == "sgd_step") { return self.function_type([same_rank, same_rank, 3, 3], 6); }
            if (name == "fill_uniform" or name == "fill_normal") { return self.function_type([1, 3, 3], 6); }
            if (arguments.length() != 3) { self.fail("Tensor matrix operation requires rank 2"); return 0; }
            if (name == "matmul") { return self.defer_matmul(owner); }
            if (name == "add_bias") { return self.function_type([vector], owner); }
            if (name == "sum_rows") { return self.function_type(new Array[Int](0), self.intern("Tensor", [arguments[0], arguments[2]])); }
            if (name == "softmax") { return self.function_type(new Array[Int](0), owner); }
            var result = owner;
            if (name == "cross_entropy") { result = 3; }
            if (name == "correct_count") { result = 1; }
            return self.function_type([self.intern("Array", [1])], result);
        }
        self.fail("Unknown Tensor method: " + name); return 0;
    }
    def tensor_signature(var self : Self, name : String, supplied : Array[Int]) : Int {
        val result = self.tensor_type(supplied, false);
        if (self.error != "") { return 0; }
        val arguments = self.types.items[result].children;
        val mode = tensor.intrinsic(name); val inputs = ast.nodes();
        if (mode >= 6 and mode <= 8) {
            val scalar = tensor.scalar(self.types.items[arguments[0]].text);
            if (scalar != 2 and scalar != 3) { self.fail("Tensor random initialization requires F32 or F64"); return 0; }
            if (mode == 8 and arguments.length() != 3) { self.fail("Tensor Xavier initialization requires rank 2"); return 0; }
            inputs.push(1);
        }
        if (mode == 2) { inputs.push(tensor.scalar(self.types.items[arguments[0]].text)); }
        if (mode == 3) { inputs.push(self.intern("Array", [tensor.scalar(self.types.items[arguments[0]].text)])); }
        if (mode == 4 or mode == 5) { inputs.push(self.intern("TensorInput", [arguments[0]])); }
        var dynamic = false;
        for (i in 1:arguments.length()) { if (self.types.items[arguments[i]].tag == "DynDim") { dynamic = true; } }
        if (dynamic or mode == 9) { inputs.push(self.intern("Array", [1])); }
        return self.function_type(inputs.array(), result);
    }
    def syntax_node(var self : Self, tag : String, text : String, children : Array[Int]) : Int {
        var next = self.method_ids.get("@tensor:next-node");
        if (next < 0) { next = self.tree.nodes.length(); }
        if (next >= self.tree.nodes.length()) {
            val nodes = new Array[ast.Node](next*2+32, ast.Node("Error", "", new Array[Int](0)));
            val types = new Array[Int](nodes.length(), -1);
            for (i in 0:next) { nodes[i] = self.tree.nodes[i]; types[i] = self.expression_types[i]; }
            self.tree.nodes = nodes; self.expression_types = types;
        }
        self.tree.nodes[next] = ast.Node(tag, text, children);
        self.method_ids.put("@tensor:next-node", next+1); return next;
    }
    def tensor_copy(var self : Self, index : Int, scope : Scope) : Int {
        val node = self.tree.nodes[index]; val tag = node.tag;
        if (str.starts_with(tag, "T") and tag != "TypeArg" and tag != "TypeParam") {
            return self.syntax_node("TResolvedType", "%d" % (self.annotation(index, scope),), new Array[Int](0));
        }
        val children = ast.nodes();
        for (i in 0:node.children.length()) { children.push(self.tensor_copy(node.children[i], scope)); }
        return self.syntax_node(tag, node.text, children.array());
    }
    def tensor_instance(var self : Self, index : Int, arguments : Array[Int], env : Scope) : String {
        val node = self.tree.nodes[index]; var name = "@tensor:" + node.text;
        for (i in 0:arguments.length()) { name = name + ":" + ("%d" % (arguments[i],)); }
        if (self.method_ids.get(name) >= 0) { return name; }
        var count = self.method_ids.get("@tensor:instances"); if (count < 0) { count = 0; }
        if (count >= 256) { self.fail("Tensor generic specialization limit exceeded"); return name; }
        self.method_ids.put("@tensor:instances", count+1);
        val generic = self.tree.nodes[node.children[0]].children;
        if (tensor.intrinsic(node.text) >= 0) {
            val signature = self.types.items[self.tensor_signature(node.text, arguments)].children;
            val params = ast.nodes(); val inputs = ast.nodes();
            for (i in 0:signature.length()-1) {
                val arg = "@arg" + ("%d" % (i,));
                val annotation = self.syntax_node("TResolvedType", "%d" % (signature[i],), new Array[Int](0));
                val immutable = self.syntax_node("Immutable", "", new Array[Int](0));
                params.push(self.syntax_node("Param", arg, [immutable, annotation]));
                inputs.push(self.syntax_node("EVar", arg, new Array[Int](0)));
            }
            val result = signature[signature.length()-1];
            val annotation = self.syntax_node("TResolvedType", "%d" % (result,), new Array[Int](0));
            val optional = self.syntax_node("Some", "", [annotation]);
            val values = self.syntax_node("List", "", inputs.array());
            val expression = self.syntax_node("ETensorIntrinsic", "%d" % (tensor.intrinsic(node.text),), [annotation, values]);
            val returns = self.syntax_node("SReturn", "", [expression]);
            val body = self.syntax_node("Program", "", [returns]);
            val parameters = self.syntax_node("List", "", params.array());
            val definition = self.syntax_node("SDef", name, [parameters, optional, body]);
            self.method_ids.put(name, definition);
            val root = self.tree.nodes[self.tree.root]; val statements = ast.nodes();
            for (i in 0:root.children.length()) { statements.push(root.children[i]); }
            statements.push(definition); self.tree.nodes[self.tree.root] = ast.Node(root.tag, root.text, statements.array());
            self.define_named(definition, Scope(env.vars.copy(), env.funcs.copy(), env.aliases, env.alias_defs, -1, 0, 0), false, name);
            return name;
        }
        val stored = self.template_scopes[index];
        val lexical = Scope(stored.vars.copy(), stored.funcs.copy(), stored.aliases.copy(), stored.alias_defs.copy(), -1, 0, 0);
        val scope = self.tensor_parameter_scope(lexical, generic, arguments);
        if (self.error != "") { return name; }
        val params = self.tensor_copy(node.children[1], scope);
        val result = self.tensor_copy(node.children[2], scope);
        val body = self.tensor_copy(node.children[3], scope);
        var definition = self.syntax_node("SDef", name, [params, result, body]);
        val external = self.tree.nodes[body].tag == "ExternBody";
        if (external) {
            definition = self.syntax_node("SExternDef", name, [params, self.tree.nodes[result].children[0], body]);
        }
        self.method_ids.put(name, definition);
        val root = self.tree.nodes[self.tree.root]; val statements = ast.nodes();
        for (i in 0:root.children.length()) { statements.push(root.children[i]); }
        statements.push(definition); self.tree.nodes[self.tree.root] = ast.Node(root.tag, root.text, statements.array());
        # Type arguments stay in the type namespace while checking the body;
        # same-named value parameters and locals remain ordinary values.
        self.define_named(definition, scope, external, name);
        return name;
    }
    def same(var self : Self, left : Int, right : Int) : Bool {
        self.inference_context(left,right); self.inference_context(right,left);
        if (left == right) { return true; }
        if (self.types.items[left].tag == "Deferred" and self.types.items[right].tag == "Deferred") {
            val a = self.deferred[self.method_ids.get("@infer:type:" + ("%d" % (left,)))];
            val b = self.deferred[self.method_ids.get("@infer:type:" + ("%d" % (right,)))];
            a.constraints.node("Constraint","",[self.types.items[left].children[0],right]);
            b.constraints.node("Constraint","",[self.types.items[right].children[0],left]);
            return true;
        }
        if (left == 0 or right == 0) { return not self.new_relation(left) and not self.new_relation(right) and not self.constant_argument(left) and not self.constant_argument(right); }
        val a = self.types.items[left]; val b = self.types.items[right];
        if (a.tag == "Union" or b.tag == "Union" or a.tag == "EnumCase" or b.tag == "Enum") { return self.union_member(left, right); }
        if (b.tag == "TensorInput") { return a.tag == "Tensor" and self.equivalent(a.children[0], b.children[0]); }
        if (a.tag == "Tensor" or b.tag == "Tensor") {
            if (a.tag != b.tag or a.children.length() != b.children.length() or not self.equivalent(a.children[0], b.children[0])) { return false; }
            for (i in 1:a.children.length()) {
                if (self.types.items[b.children[i]].tag != "DynDim" and not self.equivalent(a.children[i], b.children[i])) { return false; }
            }
            return true;
        }
        if (a.tag == "Func" and b.tag == "Func") {
            if (a.children.length() == 1 or b.children.length() == 1) {
                return a.children.length() == 1 and b.children.length() == 1 and self.component_same(a.children[0], b.children[0]);
            }
            return self.component_same(a.children[0], b.children[0]) and self.component_same(self.remaining(left, 1), self.remaining(right, 1));
        }
        if ((a.tag == "Record" or a.tag == "Variant") and b.tag == "Trait") {
            for (i in 1:self.trait_impls.count) {
                val implementation = self.trait_impls.items[i];
                if (implementation.tag == a.text and implementation.text == b.text) {
                    val owner = self.types.items[implementation.children[0]];
                    var packed = false;
                    if (owner.children.length() > 0) { packed = self.types.items[owner.children[owner.children.length()-1]].tag == "ConstPack"; }
                    if (owner.children.length() == a.children.length() or (packed and a.children.length() >= owner.children.length()-1)) {
                        val substitutions = support.table(); var valid = true;
                        for (j in 0:owner.children.length()) {
                            val param = self.types.items[owner.children[j]];
                            if (param.tag == "ConstPack") {
                                val values = ast.nodes();
                                for (k in j:a.children.length()) {
                                    if (self.types.items[a.children[k]].tag != "ConstInt") { valid = false; }
                                    values.push(a.children[k]);
                                }
                                substitutions.put(param.text, self.intern("Pack", values.array()));
                            } else {
                                if (param.tag == "ConstParam" and self.types.items[a.children[j]].tag != "ConstInt") { valid = false; }
                                if (param.tag == "TypeParam" and self.constant_argument(a.children[j])) { valid = false; }
                                substitutions.put(param.text, a.children[j]);
                            }
                        }
                        val instance = self.substitute_type(implementation.children[1], substitutions);
                        if (valid and self.equivalent(instance,right)) { return true; }
                    }
                }
            }
            return false;
        }
        if (a.tag != b.tag or a.text != b.text or a.children.length() != b.children.length()) { return false; }
        for (i in 0:a.children.length()) {
            if (not self.component_same(a.children[i], b.children[i])) { return false; }
        }
        return true;
    }
    # Equality of source types ignores grouping of nonempty function arrows,
    # while retaining nominal identity and explicit zero-argument boundaries.
    def equivalent(var self : Self, left : Int, right : Int) : Bool {
        if (left == right) { return true; }
        val a = self.types.items[left]; val b = self.types.items[right];
        if (a.tag == "Deferred" or b.tag == "Deferred") { return false; }
        if (a.tag != b.tag or a.text != b.text) { return false; }
        if (a.tag == "Func" and a.children.length() > 1 and b.children.length() > 1) {
            return self.equivalent(a.children[0],b.children[0]) and self.equivalent(self.remaining(left,1),self.remaining(right,1));
        }
        if (a.children.length() != b.children.length()) { return false; }
        for (i in 0:a.children.length()) { if (not self.equivalent(a.children[i],b.children[i])) { return false; } }
        return true;
    }
    def substitute_type(var self : Self, typ : Int, substitutions : support.IntTable) : Int {
        val normal = self.inference_normal(typ);
        if (normal != typ) { return self.substitute_type(normal,substitutions); }
        val node = self.types.items[typ];
        if (node.tag == "Deferred") { return typ; }
        if (node.tag == "TypeParam" or node.tag == "ConstParam" or node.tag == "ConstPack") {
            val replacement = substitutions.get(node.text);
            if (replacement >= 0) { return self.substitute_type(replacement,NO_SUBSTITUTIONS); }
            return typ;
        }
        if (node.children.length() == 0) { return typ; }
        val values = ast.nodes();
        for (i in 0:node.children.length()) {
            val child = self.substitute_type(node.children[i], substitutions);
            self.append_argument(values, child);
        }
        val children = values.array();
        var unchanged = children.length() == node.children.length();
        if (unchanged) { for (i in 0:children.length()) { if (children[i] != node.children[i]) { unchanged = false; } } }
        if (unchanged) { return typ; }
        if (node.tag == "Record" or node.tag == "Variant" or node.tag == "Trait") { return self.inference_normal(self.nominal_application(node.tag, node.text, children)); }
        return self.inference_normal(self.intern(node.tag, children));
    }
    def intern(var self : Self, tag : String, children : Array[Int]) : Int {
        var members = children;
        if (tag == "Union") {
            val values = ast.nodes();
            for (i in 0:children.length()) { self.union_values(values, children[i]); }
            members = values.array();
            for (i in 1:members.length()) {
                val value = members[i]; var j = i;
                while (j > 0 and members[j-1] > value) { members[j] = members[j-1]; j = j - 1; }
                members[j] = value;
            }
            if (members.length() == 1) { return members[0]; }
        }
        for (i in 1:self.types.count) {
            val existing = self.types.items[i]; var equal = existing.tag == tag and existing.children.length() == members.length();
            if (equal) {
                for (j in 0:members.length()) { if (existing.children[j] != members[j]) { equal = false; } }
            }
            if (equal) { return i; }
        }
        return self.types.node(tag, "", members);
    }
    def function_type(var self : Self, params : Array[Int], result : Int) : Int {
        var tail = [result];
        if (params.length() > 0 and self.types.items[result].tag == "Func" and self.types.items[result].children.length() > 1) {
            tail = self.types.items[result].children;
        }
        val children = new Array[Int](params.length() + tail.length());
        for (i in 0:params.length()) { children[i] = params[i]; }
        for (i in 0:tail.length()) { children[params.length() + i] = tail[i]; }
        return self.intern("Func", children);
    }
    def nominal_type(var self : Self, tag : String, name : String) : Int {
        return self.nominal_application(tag, name, new Array[Int](0));
    }
    def nominal_application(var self : Self, tag : String, name : String, arguments : Array[Int]) : Int {
        for (i in 1:self.types.count) {
            val existing = self.types.items[i];
            var equal = existing.tag == tag and existing.text == name and existing.children.length() == arguments.length();
            if (equal) {
                for (j in 0:arguments.length()) { if (existing.children[j] != arguments[j]) { equal = false; } }
            }
            if (equal) { return i; }
        }
        return self.types.node(tag, name, arguments);
    }
    def nominal(var self : Self, name : String) : Int {
        if (self.records.get(name) >= 0) { return self.nominal_type("Record", name); }
        if (self.enum_name(name)) { return self.nominal_type("Enum", name); }
        return self.nominal_type("Variant", name);
    }
    def method_scope(self : Self, env : Scope, owner : Int) : Scope {
        val aliases = env.aliases.copy(); aliases.put("Self", owner);
        return Scope(env.vars.copy(), env.funcs.copy(), aliases, env.alias_defs, env.function_id, env.loop_depth, env.depth);
    }
    def record_fields(self : Self, name : String) : Array[Int] {
        return self.tree.nodes[self.tree.nodes[self.records.get(name)].children[1]].children;
    }
    def parameter_scope(var self : Self, env : Scope, params : Array[Int], arguments : Array[Int]) : Scope {
        val aliases = env.aliases.copy(); var cursor = 0;
        for (i in 0:params.length()) {
            val param = self.tree.nodes[params[i]];
            if (param.tag == "IntPackParam") {
                if (i != params.length()-1) { self.fail("Const generic parameter packs must appear last"); return env; }
                val values = ast.nodes();
                for (j in cursor:arguments.length()) {
                    if (not self.constant_argument(arguments[j])) { self.fail("Expected only Int arguments in pack"); return env; }
                    values.push(arguments[j]);
                }
                aliases.put(param.text, self.intern("Pack", values.array())); cursor = arguments.length();
            } else {
                if (cursor >= arguments.length()) { self.fail("Wrong number of generic arguments"); return env; }
                val argument = arguments[cursor]; val tag = self.types.items[argument].tag;
                if (param.tag == "TypeParam" and self.constant_argument(argument)) { self.fail("Expected a type argument"); return env; }
                if (param.tag == "IntParam" and tag != "ConstInt" and tag != "ConstParam") { self.fail("Expected an Int argument"); return env; }
                aliases.put(param.text, argument); cursor += 1;
            }
        }
        if (cursor != arguments.length()) { self.fail("Wrong number of generic arguments"); return env; }
        val result = Scope(env.vars, env.funcs, aliases, env.alias_defs, env.function_id, env.loop_depth, env.depth);
        self.check_parameter_bounds(params, result);
        return result;
    }
    def tensor_parameter_scope(var self : Self, env : Scope, params : Array[Int], arguments : Array[Int]) : Scope {
        val aliases = env.aliases.copy(); var cursor = 0;
        for (i in 0:params.length()) {
            val param = self.tree.nodes[params[i]];
            if (param.tag == "IntPackParam") {
                if (i != params.length()-1) { self.fail("Const generic parameter packs must appear last"); return env; }
                val values = ast.nodes();
                for (j in cursor:arguments.length()) {
                    var value = arguments[j]; if (value == 0) { value = self.intern("DynDim", new Array[Int](0)); }
                    val tag = self.types.items[value].tag;
                    if (tag != "ConstInt" and tag != "DynDim") { self.fail("Tensor shape packs require Int dimensions or _"); return env; }
                    values.push(value);
                }
                aliases.put(param.text, self.intern("Pack", values.array())); cursor = arguments.length();
            } else {
                if (cursor >= arguments.length()) { self.fail("Wrong number of Tensor generic arguments"); return env; }
                var argument = arguments[cursor];
                if (argument == 0 and param.tag == "IntParam") { argument = self.intern("DynDim", new Array[Int](0)); }
                val tag = self.types.items[argument].tag;
                if (param.tag == "TypeParam" and (self.constant_argument(argument) or tag == "DynDim")) { self.fail("Expected a type argument"); return env; }
                if (param.tag == "IntParam" and tag != "ConstInt" and tag != "DynDim") { self.fail("Expected an Int dimension or _"); return env; }
                aliases.put(param.text, argument); cursor += 1;
            }
        }
        if (cursor != arguments.length()) { self.fail("Wrong number of Tensor generic arguments"); }
        val result = Scope(env.vars, env.funcs, aliases, env.alias_defs, env.function_id, env.loop_depth, env.depth);
        self.check_parameter_bounds(params, result);
        return result;
    }
    def check_parameter_bounds(var self : Self, params : Array[Int], env : Scope) : Unit {
        for (i in 0:params.length()) {
            val param = self.tree.nodes[params[i]];
            if (param.tag == "TypeParam" and param.children.length() > 0) {
                val bound = self.annotation_in(param.children[0], env, support.table(), true);
                self.expect(env.aliases.get(param.text), bound, "Type argument violates bound for " + param.text);
            }
        }
    }
    def constant_argument(self : Self, typ : Int) : Bool {
        val tag = self.types.items[typ].tag;
        return tag == "ConstInt" or tag == "ConstParam" or tag == "ConstPack" or tag == "Pack";
    }
    def append_argument(self : Self, values : ast.Nodes, argument : Int) : Unit {
        val node = self.types.items[argument];
        if (node.tag == "Pack") {
            for (i in 0:node.children.length()) { values.push(node.children[i]); }
        } else { values.push(argument); }
    }
    def constant(var self : Self, spelling : String) : Int {
        var start = 0; var sign = "";
        if (str.starts_with(spelling, "-")) { start = 1; sign = "-"; }
        while (start < str.length(spelling) and str.byte_at(spelling, start) == 48) { start += 1; }
        if (start == str.length(spelling)) { return self.nominal_type("ConstInt", "0"); }
        return self.nominal_type("ConstInt", sign + str.substring(spelling, start, str.length(spelling)-start));
    }
    def require_concrete(var self : Self, typ : Int) : Unit {
        val node = self.types.items[typ];
        if (node.tag == "ConstParam" or node.tag == "ConstPack" or node.tag == "Pack" or node.tag == "TypeParam") {
            self.fail("Unresolved generic argument: " + node.text); return unit;
        }
        for (i in 0:node.children.length()) { self.require_concrete(node.children[i]); }
    }
    def scope_arguments(self : Self, env : Scope, params : Array[Int]) : Array[Int] {
        val values = ast.nodes();
        for (i in 0:params.length()) { self.append_argument(values, env.aliases.get(self.tree.nodes[params[i]].text)); }
        return values.array();
    }
    def needs_constants(self : Self, params : Array[Int]) : Bool {
        for (i in 0:params.length()) { if (self.tree.nodes[params[i]].tag != "TypeParam") { return true; } }
        return false;
    }
    def generic_scope(var self : Self, env : Scope, params : Array[Int], symbolic : Bool) : Scope {
        val names = support.table(); val aliases = env.aliases.copy();
        for (i in 0:params.length()) {
            val param = self.tree.nodes[params[i]]; val name = param.text;
            if (names.get(name) >= 0) { self.fail("Duplicate generic parameter: " + name); }
            names.put(name, i); var argument = 1;
            if (symbolic) { argument = self.nominal_type("TypeParam", name); }
            if (param.tag == "IntParam") { argument = self.nominal_type("ConstParam", name); }
            if (param.tag == "IntPackParam") { argument = self.nominal_type("ConstPack", name); }
            aliases.put(name, argument);
        }
        val result = Scope(env.vars, env.funcs, aliases, env.alias_defs, env.function_id, env.loop_depth, env.depth);
        for (i in 0:params.length()) {
            val param = self.tree.nodes[params[i]];
            if (param.tag == "TypeParam" and param.children.length() > 0) {
                self.annotation_in(param.children[0], result, support.table(), true);
            }
        }
        return result;
    }
    def definition(var self : Self, name : String) : Int {
        val record_id = self.records.get(name);
        if (record_id >= 0) { return record_id; }
        val variant = self.variants.get(name);
        if (variant >= 0) { return variant; }
        self.fail("Unknown nominal type: " + name); return -1;
    }
    def owner_type(var self : Self, name : String, arguments : Array[Int]) : Int {
        if (self.records.get(name) >= 0) { return self.nominal_application("Record", name, arguments); }
        return self.nominal_application("Variant", name, arguments);
    }
    def record_scope(var self : Self, owner : Int, env : Scope) : Scope {
        val typ = self.types.items[owner]; val definition = self.tree.nodes[self.records.get(typ.text)];
        val params = self.tree.nodes[definition.children[0]].children;
        val scope = self.parameter_scope(env, params, typ.children);
        if (params.length() > 0) {
            val fields = self.tree.nodes[definition.children[1]].children;
            for (i in 0:fields.length()) { self.annotation(self.tree.nodes[fields[i]].children[1], scope); }
        }
        return scope;
    }
    def field(self : Self, owner : Int, name : String) : Int {
        val fields = self.record_fields(self.types.items[owner].text);
        return self.find_field(fields, name);
    }
    def find_field(self : Self, fields : Array[Int], name : String) : Int {
        for (i in 0:fields.length()) { if (self.tree.nodes[fields[i]].text == name) { return fields[i]; } }
        return -1;
    }
    def collect_substitutions(var self : Self, pattern : Int, actual : Int, substitutions : support.IntTable) : Unit {
        val expected = self.types.items[pattern];
        if (expected.tag == "TypeParam") {
            val previous = substitutions.get(expected.text);
            if (previous < 0) { substitutions.put(expected.text, actual); }
            else { self.expect(actual, previous, "Conflicting inferred type for " + expected.text); }
            return unit;
        }
        val supplied = self.types.items[actual];
        if (expected.tag == "ConstParam") {
            val previous = substitutions.get(expected.text);
            if (previous < 0) { substitutions.put(expected.text, actual); }
            else { if (not self.equivalent(previous, actual)) { self.fail("Conflicting inferred dimension: " + expected.text); } }
            return unit;
        }
        if (expected.tag == "Tensor" and supplied.tag == "Tensor") {
            var packed = false;
            if (expected.children.length() > 1) { packed = self.types.items[expected.children[expected.children.length()-1]].tag == "ConstPack"; }
            if (not packed and expected.children.length() != supplied.children.length()) { self.fail("Tensor rank mismatch"); return unit; }
            if (packed and supplied.children.length() < expected.children.length()-1) { self.fail("Tensor rank mismatch"); return unit; }
            for (i in 0:expected.children.length()) {
                val pattern = self.types.items[expected.children[i]];
                if (pattern.tag == "ConstPack") {
                    val values = ast.nodes(); for (j in i:supplied.children.length()) { values.push(supplied.children[j]); }
                    val bound = self.intern("Pack", values.array()); val previous = substitutions.get(pattern.text);
                    if (previous < 0) { substitutions.put(pattern.text, bound); }
                    else { if (not self.equivalent(previous, bound)) { self.fail("Conflicting inferred Tensor shape"); } }
                } else { self.collect_substitutions(expected.children[i], supplied.children[i], substitutions); }
            }
            return unit;
        }
        if (expected.tag == "Func" and supplied.tag == "Func") {
            if (expected.children.length() == 1 and supplied.children.length() == 1) {
                self.collect_substitutions(expected.children[0], supplied.children[0], substitutions);
            } else {
                if (expected.children.length() > 1 and supplied.children.length() > 1) {
                    self.collect_substitutions(expected.children[0], supplied.children[0], substitutions);
                    self.collect_substitutions(self.remaining(pattern, 1), self.remaining(actual, 1), substitutions);
                }
            }
            return unit;
        }
        if (expected.tag == supplied.tag and expected.text == supplied.text and expected.children.length() == supplied.children.length()) {
            for (i in 0:expected.children.length()) { self.collect_substitutions(expected.children[i], supplied.children[i], substitutions); }
        }
    }
    def construct(var self : Self, name : String, args : Array[Int], env : Scope, explicit : Array[Int]) : Int {
        val definition = self.tree.nodes[self.records.get(name)];
        return self.construct_nominal("Record", name, self.record_fields(name), self.tree.nodes[definition.children[0]].children, args, env, explicit);
    }
    def construct_nominal(var self : Self, tag : String, name : String, fields : Array[Int], params : Array[Int], args : Array[Int], env : Scope, explicit : Array[Int]) : Int {
        val supplied = self.supplied_fields("constructor " + name, fields, args);
        if (self.error != "") { return 0; }
        val actual = new Array[Int](fields.length());
        for (i in 0:args.length()) {
            val arg = self.tree.nodes[args[i]]; var field = i;
            if (arg.tag == "NamedArg") {
                for (j in 0:fields.length()) { if (self.tree.nodes[fields[j]].text == arg.text) { field = j; } }
            }
            actual[field] = self.infer(arg.children[0], env, -1);
        }
        var arguments = explicit;
        if (arguments.length() == 0 and params.length() > 0) {
            if (self.needs_constants(params)) { self.fail("Constructor " + name + " requires explicit const generic arguments"); return 0; }
            val placeholders = new Array[Int](params.length());
            for (i in 0:params.length()) { placeholders[i] = self.nominal_type("TypeParam", self.tree.nodes[params[i]].text); }
            val inference = self.parameter_scope(env, params, placeholders); val substitutions = support.table();
            for (i in 0:fields.length()) {
                self.collect_substitutions(self.annotation(self.tree.nodes[fields[i]].children[1], inference), actual[i], substitutions);
            }
            arguments = new Array[Int](params.length());
            for (i in 0:params.length()) {
                val param = self.tree.nodes[params[i]].text; val typ = substitutions.get(param);
                if (typ < 0 and tag == "Record") { self.fail("Cannot infer generic argument " + param + " for record " + name); return 0; }
                if (typ < 0) { arguments[i] = 0; } else { arguments[i] = typ; }
            }
        }
        val scope = self.parameter_scope(env, params, arguments);
        for (i in 0:arguments.length()) { self.require_concrete(arguments[i]); }
        for (i in 0:fields.length()) {
            val field = self.tree.nodes[fields[i]];
            self.expect(actual[i], self.annotation(field.children[1], scope), "Type mismatch for field " + field.text + " in record " + name);
        }
        return self.nominal_application(tag, name, arguments);
    }
    def supplied_fields(var self : Self, label : String, fields : Array[Int], args : Array[Int]) : support.IntTable {
        val supplied = support.table();
        var named = false; var positional = false;
        for (i in 0:args.length()) {
            val arg = self.tree.nodes[args[i]];
            if (arg.tag == "NamedArg") { named = true; } else { positional = true; }
        }
        if (named and positional) { self.fail("Cannot mix positional and named arguments in " + label); return supplied; }
        if (args.length() != fields.length()) { self.fail("Wrong number of field initializers for " + label); return supplied; }
        for (i in 0:args.length()) {
            val arg = self.tree.nodes[args[i]]; var field_name = self.tree.nodes[fields[i]].text;
            if (named) {
                field_name = arg.text;
                if (self.find_field(fields, field_name) < 0) {
                    self.fail("Unknown field initializer " + field_name + " in " + label); return supplied;
                }
            }
            if (named and supplied.get(field_name) >= 0) { self.fail("Duplicate field initializer in " + label + ": " + field_name); return supplied; }
            supplied.put(field_name, arg.children[0]);
        }
        return supplied;
    }
    def find_constructor(self : Self, name : String) : Int {
        var found = -1;
        for (i in 1:self.constructors.count) {
            val ctor = self.constructors.items[i];
            if (self.variants.get(ctor.tag) == ctor.children[1] and support.constructor_matches(name, ctor.text)) {
                if (found >= 0) { return -2; }
                found = i;
            }
        }
        return found;
    }
    def constructor_fields(self : Self, id : Int) : Array[Int] {
        return self.tree.nodes[self.tree.nodes[self.constructors.items[id].children[0]].children[0]].children;
    }
    def variant_construct(var self : Self, id : Int, args : Array[Int], env : Scope, explicit : Array[Int]) : Int {
        val ctor = self.constructors.items[id]; val definition = self.tree.nodes[ctor.children[1]];
        val result = self.construct_nominal("Variant", ctor.tag, self.constructor_fields(id), self.tree.nodes[definition.children[0]].children, args, env, explicit);
        if (definition.tag == "SEnumDef") { return self.nominal_type("EnumCase", ctor.text); }
        return result;
    }
    def constructor_value(var self : Self, id : Int, env : Scope, explicit : Array[Int]) : Int {
        val ctor = self.constructors.items[id]; val fields = self.constructor_fields(id);
        if (fields.length() == 0) { self.fail("Constructor " + ctor.text + " must be called as " + ctor.text + "()"); return 0; }
        val definition = self.tree.nodes[ctor.children[1]]; val params = self.tree.nodes[definition.children[0]].children;
        var arguments = explicit;
        if (arguments.length() == 0) {
            if (self.needs_constants(params)) { self.fail("Constructor " + ctor.text + " requires explicit const generic arguments"); return 0; }
            arguments = new Array[Int](params.length());
        }
        val scope = self.parameter_scope(env, params, arguments);
        for (i in 0:arguments.length()) { self.require_concrete(arguments[i]); }
        val types = new Array[Int](fields.length()+1);
        for (i in 0:fields.length()) { types[i] = self.annotation(self.tree.nodes[fields[i]].children[1], scope); }
        types[fields.length()] = self.nominal_application("Variant", ctor.tag, arguments);
        return self.intern("Func", types);
    }
    def variant_definition(var self : Self, index : Int, env : Scope) : Unit {
        if (env.depth != 0) { self.fail("Variant types are only supported at top level"); return unit; }
        val node = self.tree.nodes[index]; val constructors = self.tree.nodes[node.children[1]].children;
        if (self.enum_owner(node.text) != "" or self.enum_name(node.text)) { self.fail("Cannot redefine enum type: " + node.text); return unit; }
        if (node.tag == "SEnumDef") {
            if (node.text == "_") { self.fail("enum type name cannot be _"); return unit; }
            if (self.records.get(node.text) >= 0 or self.variants.get(node.text) >= 0 or self.traits.get(node.text) >= 0 or env.alias_defs.get(node.text) >= 0 or self.enum_owner(node.text) != "") { self.fail("Duplicate enum type: " + node.text); return unit; }
            for (i in 0:constructors.length()) {
                val name = self.tree.nodes[constructors[i]].text;
                if (name == "_") { self.fail("enum case type name cannot be _"); return unit; }
                if (name == node.text or self.records.get(name) >= 0 or self.variants.get(name) >= 0 or self.traits.get(name) >= 0 or env.alias_defs.get(name) >= 0) { self.fail("Duplicate enum case type: " + name); return unit; }
            }
        }
        val names = support.table();
        val params = self.tree.nodes[node.children[0]].children;
        val scope = self.generic_scope(env, params, self.tensor_template(index));
        val aliases = scope.aliases.copy();
        val validation = Scope(env.vars, env.funcs, aliases, env.alias_defs, env.function_id, env.loop_depth, env.depth);
        for (i in 0:constructors.length()) {
            val ctor = self.tree.nodes[constructors[i]];
            if (self.find_constructor(ctor.text) >= 0) { self.fail("Duplicate constructor name: " + ctor.text); }
        }
        self.variants.put(node.text, index);
        for (i in 0:constructors.length()) {
            val ctor = self.tree.nodes[constructors[i]];
            if (names.get(ctor.text) >= 0) { self.fail("Duplicate constructor in variant " + node.text + ": " + ctor.text); }
            if (self.find_constructor(ctor.text) >= 0) { self.fail("Duplicate constructor name: " + ctor.text); }
            names.put(ctor.text, i);
            val fields = self.tree.nodes[ctor.children[0]].children;
            for (j in 0:fields.length()) { self.annotation_in(self.tree.nodes[fields[j]].children[1], validation, support.table(), true); }
        }
        if (self.error != "") { return unit; }
        self.variants.put(node.text, index);
        for (i in 0:constructors.length()) {
            val ctor = self.tree.nodes[constructors[i]];
            self.constructors.node(node.text, ctor.text, [constructors[i], index]);
        }
    }
    def method_type(var self : Self, owner : Int, name : String, env : Scope) : Int {
        if (self.error != "") { return 0; }
        val typ = self.types.items[owner];
        if (owner == 0) { return 0; }
        if (typ.tag == "Tensor") { return self.tensor_method(owner, name); }
        if (typ.tag == "Array" and name == "length") { return self.function_type(new Array[Int](0), 1); }
        if (typ.tag == "Array" and name == "iter") { return self.function_type(new Array[Int](0), self.intern("Iterator", typ.children)); }
        if (typ.tag == "Iterator" and name == "has_next") { return self.function_type(new Array[Int](0), 4); }
        if (typ.tag == "Iterator" and name == "next") { return self.function_type(new Array[Int](0), typ.children[0]); }
        if (typ.tag == "Trait") { return self.trait_method_type(owner, name, env); }
        if (typ.tag != "Record" and typ.tag != "Variant") { self.fail("Unknown field or method: " + name); return 0; }
        val id = self.method_ids.get(typ.text + "\n" + name);
        if (id < 0) { self.fail("Unknown method " + name + " on record " + typ.text); return 0; }
        val method = self.tree.nodes[self.methods.items[id].children[0]];
        val params = self.tree.nodes[method.children[0]].children;
        val impl_params = self.tree.nodes[self.methods.items[id].children[1]].children;
        # parameter_scope binds a trailing pack at every rank, including zero.
        val scope = self.method_scope(self.parameter_scope(env, impl_params, typ.children), owner);
        val children = new Array[Int](params.length());
        if (self.annotation(self.tree.nodes[params[0]].children[1], scope) != owner) {
            self.fail("Method " + name + " on record " + typ.text + " must use Self as first parameter"); return 0;
        }
        for (i in 1:params.length()) { children[i-1] = self.annotation(self.tree.nodes[params[i]].children[1], scope); }
        var result = 6; val annotation = self.tree.nodes[method.children[1]];
        if (annotation.tag == "Some") { result = self.annotation(annotation.children[0], scope); }
        # Bound methods retain their declared return function as a nested type.
        children[children.length()-1] = result;
        return self.intern("Func", children);
    }
    def protocol(var self : Self, owner : Int, name : String, env : Scope) : Int {
        val typ = self.method_type(owner, name, env); val method = self.types.items[typ];
        if (method.tag != "Func" or method.children.length() != 1) {
            self.fail("Method " + name + " must not require explicit arguments in for loop protocol"); return 0;
        }
        return method.children[0];
    }
    def record_definition(var self : Self, index : Int, env : Scope) : Unit {
        val node = self.tree.nodes[index];
        if (env.depth != 0) { self.fail("Records are only supported at top level"); return unit; }
        if (self.enum_name(self.tree.nodes[index].text) or self.enum_owner(self.tree.nodes[index].text) != "") { self.fail("Cannot redefine enum type: " + self.tree.nodes[index].text); return unit; }
        val params = self.tree.nodes[node.children[0]].children;
        val validation = self.generic_scope(env, params, self.tensor_template(index));
        val fields = self.tree.nodes[node.children[1]].children; val names = support.table();
        for (i in 0:fields.length()) {
            val field = self.tree.nodes[fields[i]];
            if (names.get(field.text) >= 0) { self.fail("Duplicate field in record " + node.text + ": " + field.text); }
            names.put(field.text, i); self.annotation_in(field.children[1], validation, support.table(), true);
        }
        if (self.error == "") { self.records.put(node.text, index); }
    }
    def implementation(var self : Self, index : Int, env : Scope) : Unit {
        val node = self.tree.nodes[index];
        if (self.enum_name(node.text) or self.enum_owner(node.text) != "") { self.unavailable("enum method implementations"); return unit; }
        if (env.depth != 0) { self.fail("Implementations are only supported at top level"); return unit; }
        if (self.records.get(node.text) < 0 and self.variants.get(node.text) < 0) { self.fail("Unbound type: " + node.text); return unit; }
        val definition = self.tree.nodes[self.definition(node.text)];
        val impl_params = self.tree.nodes[node.children[0]].children;
        if (self.tree.nodes[definition.children[0]].children.length() != impl_params.length()) {
            self.fail("Wrong number of implementation type parameters: " + node.text); return unit;
        }
        val scope = self.generic_scope(env, impl_params, true);
        val arguments = self.scope_arguments(scope, impl_params);
        val owner = self.owner_type(node.text, arguments); val signature_scope = self.method_scope(scope, owner);
        val methods = self.tree.nodes[node.children[1]].children;
        for (i in 0:methods.length()) {
            val method = self.tree.nodes[methods[i]]; val key = node.text + "\n" + method.text;
            if (self.method_ids.get(key) >= 0) { self.fail("Duplicate method in implementation for " + node.text + ": " + method.text); return unit; }
            val params = self.tree.nodes[method.children[0]].children;
            if (params.length() == 0) { self.fail("Method " + method.text + " must declare self parameter"); return unit; }
            val receiver = self.tree.nodes[self.tree.nodes[params[0]].children[1]];
            var valid_receiver = receiver.tag == "TNamedType" and receiver.text == "Self";
            if (impl_params.length() == 0 and receiver.tag == "TNamedType" and receiver.text == node.text) { valid_receiver = true; }
            if (impl_params.length() > 0 and receiver.tag == "TAppliedType" and receiver.text == node.text) {
                val args = self.tree.nodes[receiver.children[0]].children;
                valid_receiver = args.length() == impl_params.length();
                if (valid_receiver) {
                    for (j in 0:args.length()) {
                        val arg = self.tree.nodes[args[j]]; val value = self.tree.nodes[arg.children[0]];
                        val param = self.tree.nodes[impl_params[j]]; var expected_tag = "TNamedType"; var expected_arg = "TypeArg";
                        if (param.tag == "IntParam") { expected_tag = "ConstName"; expected_arg = "ConstArg"; }
                        if (param.tag == "IntPackParam") { expected_tag = "ConstPack"; expected_arg = "ConstArg"; }
                        if (arg.tag != expected_arg or value.tag != expected_tag or value.text != param.text) { valid_receiver = false; }
                    }
                }
            }
            if (not valid_receiver or self.annotation(self.tree.nodes[params[0]].children[1], signature_scope) != owner) {
                self.fail("Method " + method.text + " on record " + node.text + " must use Self as first parameter"); return unit;
            }
            self.method_ids.put(key, self.methods.node(node.text, method.text, [methods[i], node.children[0]]));
        }
    }
    def validate_methods(var self : Self, env : Scope) : Unit {
        self.checking_method = true;
        for (i in self.method_start:self.methods.count) {
            if (self.error == "") {
                val method = self.methods.items[i];
                val params = self.tree.nodes[method.children[1]].children;
                val values = ast.nodes();
                for (j in 0:params.length()) {
                    val param = self.tree.nodes[params[j]];
                    if (param.tag == "TypeParam") { values.push(0); }
                    if (param.tag == "IntParam") { values.push(self.constant("0")); }
                    # Abstract pack bodies use a single zero, matching method arity.
                    if (param.tag == "IntPackParam") { values.push(self.constant("0")); }
                }
                val arguments = values.array();
                val method_node = self.tree.nodes[method.children[0]];
                if (self.tree.nodes[method_node.children[2]].tag == "None") {
                    # Cached declaration stub: signatures are already registered.
                } else {
                val owner = self.owner_type(method.tag, arguments);
                val scope = self.method_scope(self.parameter_scope(env, params, arguments), owner);
                if (DEBUG_TIMING) {
                    val before = debug.clock_ms();
                    self.define_named(method.children[0], scope, false, "<method:" + method.tag + "." + method.text + ">");
                    val elapsed = debug.clock_ms() - before;
                    if (20 <= elapsed) {
                        debug.mark("typecheck method " + method.tag + "." + method.text + " +" + ("%d" % (elapsed,)) + "ms");
                    }
                } else {
                    self.define_named(method.children[0], scope, false, "<method:" + method.tag + "." + method.text + ">");
                }
                }
            }
        }
        self.checking_method = false;
    }
    def contains_self(self : Self, index : Int) : Bool {
        val node = self.tree.nodes[index];
        if (node.tag == "TNamedType" and node.text == "Self") { return true; }
        for (i in 0:node.children.length()) { if (self.contains_self(node.children[i])) { return true; } }
        return false;
    }
    def trait_definition(var self : Self, index : Int, env : Scope) : Unit {
        if (env.depth != 0) { self.fail("Traits are only supported at top level"); return unit; }
        if (self.enum_name(self.tree.nodes[index].text) or self.enum_owner(self.tree.nodes[index].text) != "") { self.fail("Cannot redefine enum type: " + self.tree.nodes[index].text); return unit; }
        val node = self.tree.nodes[index]; val scope = self.generic_scope(env, self.tree.nodes[node.children[0]].children, false);
        scope.aliases.put("Self", 1);
        val methods = self.tree.nodes[node.children[1]].children; val names = support.table();
        for (i in 0:methods.length()) {
            val method = self.tree.nodes[methods[i]]; val params = self.tree.nodes[method.children[0]].children;
            if (names.get(method.text) >= 0) { self.fail("Duplicate trait method: " + method.text); }
            names.put(method.text, i);
            if (params.length() == 0) { self.fail("Trait method must declare self: " + method.text); return unit; }
            val receiver = self.tree.nodes[self.tree.nodes[params[0]].children[1]];
            if (receiver.tag != "TNamedType" or receiver.text != "Self") { self.fail("Trait method must use Self as first parameter"); }
            for (j in 0:params.length()) { self.annotation_in(self.tree.nodes[params[j]].children[1], scope, support.table(), true); }
            val result = self.tree.nodes[method.children[1]];
            if (result.tag == "Some") { self.annotation_in(result.children[0], scope, support.table(), true); }
        }
        if (self.error == "") { self.traits.put(node.text, index); }
    }
    def trait_method_type(var self : Self, owner : Int, name : String, env : Scope) : Int {
        val typ = self.types.items[owner]; val definition = self.tree.nodes[self.traits.get(typ.text)];
        val id = self.find_field(self.tree.nodes[definition.children[1]].children, name);
        if (id < 0) { self.fail("Unknown method " + name + " on trait " + typ.text); return 0; }
        val method = self.tree.nodes[id]; val params = self.tree.nodes[method.children[0]].children;
        for (i in 1:params.length()) {
            if (self.contains_self(self.tree.nodes[params[i]].children[1])) { self.fail("Trait method is not object safe: " + name); return 0; }
        }
        val result_annotation = self.tree.nodes[method.children[1]];
        if (result_annotation.tag == "Some") {
            val result = self.tree.nodes[result_annotation.children[0]];
            if (self.contains_self(result_annotation.children[0]) and (result.tag != "TNamedType" or result.text != "Self")) {
                self.fail("Trait method is not object safe: " + name); return 0;
            }
        }
        val scope = self.method_scope(self.parameter_scope(env, self.tree.nodes[definition.children[0]].children, typ.children), owner);
        val types = new Array[Int](params.length());
        for (i in 1:params.length()) { types[i-1] = self.annotation(self.tree.nodes[params[i]].children[1], scope); }
        types[types.length()-1] = 6;
        if (result_annotation.tag == "Some") { types[types.length()-1] = self.annotation(result_annotation.children[0], scope); }
        return self.intern("Func", types);
    }
    def trait_implementation(var self : Self, index : Int, env : Scope) : Unit {
        if (env.depth != 0) { self.fail("Implementations are only supported at top level"); return unit; }
        val node = self.tree.nodes[index]; val trait_id = self.traits.get(node.text);
        if (trait_id < 0) { self.fail("Unknown trait: " + node.text); return unit; }
        val name = self.tree.nodes[node.children[1]].text;
        if (self.enum_name(name) or self.enum_owner(name) != "") { self.unavailable("enum trait implementations"); return unit; }
        val nominal_id = self.definition(name);
        if (nominal_id < 0) { return unit; }
        val definition = self.tree.nodes[nominal_id]; val impl_params = self.tree.nodes[node.children[2]].children;
        if (self.tree.nodes[definition.children[0]].children.length() != impl_params.length()) {
            self.fail("Wrong number of implementation type parameters: " + name); return unit;
        }
        val scope = self.generic_scope(env, impl_params, true); val arguments = self.scope_arguments(scope, impl_params);
        val owner = self.owner_type(name, arguments); val actual_scope = self.method_scope(scope, owner);
        val trait_args = self.type_arguments(node.children[0], scope, support.table(), false);
        val trait_definition = self.tree.nodes[trait_id];
        val expected_scope = self.method_scope(self.parameter_scope(env, self.tree.nodes[trait_definition.children[0]].children, trait_args), owner);
        val methods = self.tree.nodes[node.children[3]].children; val declarations = self.tree.nodes[trait_definition.children[1]].children;
        val names = support.table();
        for (i in 0:methods.length()) {
            val method = self.tree.nodes[methods[i]]; val declaration_id = self.find_field(declarations, method.text);
            if (declaration_id < 0) { self.fail("Method not declared by trait: " + method.text); return unit; }
            val key = name + "\n" + method.text;
            if (names.get(method.text) >= 0 or self.method_ids.get(key) >= 0) { self.fail("Duplicate implementation method: " + method.text); return unit; }
            names.put(method.text, i);
            val declaration = self.tree.nodes[declaration_id];
            val params = self.tree.nodes[method.children[0]].children; val expected = self.tree.nodes[declaration.children[0]].children;
            if (params.length() != expected.length()) { self.fail("Trait method signature mismatch: " + method.text); return unit; }
            for (j in 0:params.length()) {
                val a = self.tree.nodes[params[j]]; val b = self.tree.nodes[expected[j]];
                if (self.tree.nodes[a.children[0]].tag != self.tree.nodes[b.children[0]].tag
                    or self.annotation(a.children[1], actual_scope) != self.annotation(b.children[1], expected_scope)) {
                    self.fail("Trait method signature mismatch: " + method.text);
                }
            }
            var actual_result = 6; var expected_result = 6;
            val a = self.tree.nodes[method.children[1]]; val b = self.tree.nodes[declaration.children[1]];
            if (a.tag == "Some") { actual_result = self.annotation(a.children[0], actual_scope); }
            if (b.tag == "Some") { expected_result = self.annotation(b.children[0], expected_scope); }
            if (not self.equivalent(actual_result,expected_result)) { self.fail("Trait method return type mismatch: " + method.text); }
            self.method_ids.put(key, self.methods.node(name, method.text, [methods[i], node.children[2]]));
        }
        for (i in 0:declarations.length()) {
            if (names.get(self.tree.nodes[declarations[i]].text) < 0) { self.fail("Missing trait method: " + self.tree.nodes[declarations[i]].text); }
        }
        self.trait_impls.node(name, node.text, [owner, self.nominal_application("Trait", node.text, trait_args)]);
    }
    def remaining(var self : Self, typ : Int, consumed : Int) : Int {
        val args = self.types.items[typ].children;
        if (consumed == args.length() - 1) { return args[consumed]; }
        val rest = new Array[Int](args.length() - consumed);
        for (i in 0:rest.length()) { rest[i] = args[consumed + i]; }
        return self.intern("Func", rest);
    }
    def numeric(self : Self, typ : Int) : Bool { return typ == 0 or typ == 1 or typ == 2 or typ == 3; }
    def expect(var self : Self, actual : Int, expected : Int, message : String) : Unit {
        if (not self.same(actual, expected)) { self.fail(message); }
    }
    def annotation(var self : Self, index : Int, env : Scope) : Int {
        return self.annotation_in(index, env, support.table(), false);
    }
    def alias_type(var self : Self, index : Int, arguments : Array[Int], env : Scope, expanding : support.IntTable, validating : Bool) : Int {
        val node = self.tree.nodes[index]; val params = self.tree.nodes[node.children[0]].children;
        if (expanding.get(node.text) >= 0) { self.fail("Cyclic type alias: " + node.text); return 0; }
        val inner = self.parameter_scope(env, params, arguments);
        val active = expanding.copy(); active.put(node.text, index);
        return self.annotation_in(node.children[1], inner, active, validating);
    }
    def type_argument(var self : Self, index : Int, env : Scope, expanding : support.IntTable, validating : Bool) : Int {
        val arg = self.tree.nodes[index]; val value = self.tree.nodes[arg.children[0]];
        if (arg.tag == "TypeArg") { return self.annotation_in(arg.children[0], env, expanding, validating); }
        # The parser represents bare type names in argument position as ConstName.
        if (arg.tag == "ConstArg" and value.tag == "ConstName") {
            if (value.text == "_") { return 0; }
            val binding = env.aliases.get(value.text);
            if (binding >= 0) {
                if (self.types.items[binding].tag == "ConstPack" or self.types.items[binding].tag == "Pack") {
                    self.fail("Const generic parameter pack " + value.text + " must be expanded with ..."); return 0;
                }
                return binding;
            }
            return self.named_type(value.text, env, expanding, validating);
        }
        if (arg.tag == "ConstArg" and value.tag == "ConstInt") { return self.constant(value.text); }
        if (arg.tag == "ConstArg" and value.tag == "ConstPack") {
            val binding = env.aliases.get(value.text);
            if (binding >= 0) {
                val tag = self.types.items[binding].tag;
                if (tag == "ConstPack" or tag == "Pack") { return binding; }
            }
            self.fail("Unbound const generic parameter pack: " + value.text); return 0;
        }
        self.fail("Expected a type argument"); return 0;
    }
    def type_arguments(var self : Self, index : Int, env : Scope, expanding : support.IntTable, validating : Bool) : Array[Int] {
        val args = self.tree.nodes[index].children; val values = ast.nodes();
        for (i in 0:args.length()) { self.append_argument(values, self.type_argument(args[i], env, expanding, validating)); }
        return values.array();
    }
    def named_type(var self : Self, name : String, env : Scope, expanding : support.IntTable, validating : Bool) : Int {
        if (name == "Tensor") { self.fail("Tensor requires dtype and shape arguments"); return 0; }
        if (name == "_") { return 0; }
        val typ = env.aliases.get(name);
        if (typ >= 0) {
            if (self.constant_argument(typ)) { self.fail("Const generic parameter " + name + " cannot appear in type position"); return 0; }
            return typ;
        }
        val definition = env.alias_defs.get(name);
        if (definition >= 0) {
            if (self.tree.nodes[self.tree.nodes[definition].children[0]].children.length() > 0) { self.fail("Type alias requires generic arguments: " + name); return 0; }
            return self.alias_type(definition, new Array[Int](0), env, expanding, validating);
        }
        if (self.traits.get(name) >= 0) {
            val trait_node = self.tree.nodes[self.traits.get(name)];
            if (self.tree.nodes[trait_node.children[0]].children.length() > 0) { self.fail("Trait requires type arguments: " + name); return 0; }
            return self.nominal_type("Trait", name);
        }
        if (self.records.get(name) >= 0 or self.variants.get(name) >= 0) { return self.nominal(name); }
        if (self.enum_owner(name) != "") { return self.nominal_type("EnumCase", name); }
        self.fail("Unknown type: " + name + "; use data to declare data constructors"); return 0;
    }
    def applied_type(var self : Self, name : String, arguments : Array[Int], env : Scope, expanding : support.IntTable, validating : Bool) : Int {
        if (name == "Tensor") { return self.tensor_type(arguments, validating); }
        if (self.enum_name(name) or self.enum_owner(name) != "") { self.fail("enum types do not accept generic arguments: " + name); return 0; }
        val bound = env.aliases.get(name);
        if (bound >= 0 and self.constant_argument(bound)) { self.fail("Const generic parameter cannot appear in type position: " + name); return 0; }
        if (validating and bound >= 0) {
            if (arguments.length() == 0) { return bound; }
            self.fail("Type parameter does not accept type arguments: " + name); return 0;
        }
        val definition = env.alias_defs.get(name);
        if (definition >= 0) { return self.alias_type(definition, arguments, env, expanding, validating); }
        if (self.records.get(name) >= 0) { return self.nominal_application("Record", name, arguments); }
        if (self.variants.get(name) >= 0) { return self.nominal_application("Variant", name, arguments); }
        if (self.traits.get(name) >= 0) {
            val trait_node = self.tree.nodes[self.traits.get(name)];
            self.parameter_scope(env, self.tree.nodes[trait_node.children[0]].children, arguments);
            return self.nominal_application("Trait", name, arguments);
        }
        self.fail("Unknown applied type: " + name); return 0;
    }
    def expression_type_argument(var self : Self, index : Int, env : Scope) : Int {
        if (self.error != "") { return 0; }
        val node = self.tree.nodes[index];
        if (node.tag == "EInt") { return self.constant(node.text); }
        if (node.tag == "EBinOp" and node.text == "BitOr") {
            val left = self.expression_type_argument(node.children[0], env);
            val right = self.expression_type_argument(node.children[1], env);
            if (self.constant_argument(left) or self.constant_argument(right)) { self.fail("Union members must be types"); return 0; }
            return self.intern("Union", [left, right]);
        }
        if (node.tag == "EBinOp" and node.text == "Sub") {
            val left = self.tree.nodes[node.children[0]]; val right = self.tree.nodes[node.children[1]];
            if (left.tag == "EInt" and self.constant(left.text) == self.constant("0") and right.tag == "EInt") { return self.constant("-" + right.text); }
        }
        if (node.tag == "EVar") {
            if (node.text == "_") { return 0; }
            if (node.text == "Int") { return 1; }
            if (node.text == "Float") { return 2; }
            if (node.text == "Double") { return 3; }
            if (node.text == "Bool") { return 4; }
            if (node.text == "String") { return 5; }
            if (node.text == "Unit") { return 6; }
            val bound = env.aliases.get(node.text);
            if (bound >= 0) {
                val tag = self.types.items[bound].tag;
                if (tag == "Pack" or tag == "ConstPack") { self.fail("Dimension pack must be expanded with ..."); return 0; }
                return bound;
            }
            if (env.aliases.get(node.text) < 0 and env.alias_defs.get(node.text) < 0 and self.records.get(node.text) < 0 and self.variants.get(node.text) < 0 and self.traits.get(node.text) < 0 and self.enum_owner(node.text) == "") {
                # Golden permits an unresolved const name until a signature
                # actually materializes it as a nominal integer argument.
                return self.nominal_type("ConstParam", node.text);
            }
            return self.named_type(node.text, env, support.table(), false);
        }
        if (node.tag == "ESubscript") {
            val base = self.tree.nodes[node.children[0]];
            if (base.tag == "EVar") {
                val items = self.tree.nodes[node.children[1]].children; val arguments = new Array[Int](items.length());
                for (i in 0:items.length()) { arguments[i] = self.expression_type_argument(items[i], env); }
                if (base.text == "Array") {
                    if (arguments.length() != 1) { self.fail("Array type requires exactly one type argument"); return 0; }
                    if (self.constant_argument(arguments[0])) { self.fail("Array requires a type argument"); return 0; }
                    return self.intern("Array", arguments);
                }
                if (base.text == "Tuple") {
                    if (arguments.length() == 0) { self.fail("Tuple type requires at least one type argument"); return 0; }
                    for (i in 0:arguments.length()) { if (self.constant_argument(arguments[i])) { self.fail("Tuple arguments must be types"); return 0; } }
                    return self.intern("Tuple", arguments);
                }
                for (i in 0:arguments.length()) { self.require_concrete(arguments[i]); }
                val typ = self.applied_type(base.text, arguments, env, support.table(), false);
                self.require_concrete(typ); return typ;
            }
        }
        self.fail("Generic type arguments must use simple type expressions"); return 0;
    }
    def expression_type_arguments(var self : Self, index : Int, env : Scope) : Array[Int] {
        val items = self.tree.nodes[index].children; val arguments = ast.nodes();
        for (i in 0:items.length()) {
            val node = self.tree.nodes[items[i]];
            if (node.tag == "EPackArgument") {
                val bound = env.aliases.get(node.text);
                if (bound < 0 or self.types.items[bound].tag != "Pack") { self.fail("Unresolved dimension pack: " + node.text); }
                else { self.append_argument(arguments, bound); }
            } else { arguments.push(self.expression_type_argument(items[i], env)); }
        }
        return arguments.array();
    }
    def generic_definition(var self : Self, index : Int, env : Scope) : Unit {
        if (env.depth != 0) { self.fail("Generic functions are only supported at top level"); return unit; }
        val node = self.tree.nodes[index]; val scope = self.generic_scope(env, self.tree.nodes[node.children[0]].children, self.tensor_template(index));
        val params = self.tree.nodes[node.children[1]].children; val names = support.table();
        for (i in 0:params.length()) {
            val param = self.tree.nodes[params[i]];
            if (names.get(param.text) >= 0) { self.fail("Duplicate function parameter: " + param.text); }
            names.put(param.text, i); self.annotation_in(param.children[1], scope, support.table(), true);
        }
        val result = self.tree.nodes[node.children[2]];
        if (self.tensor_template(index) and result.tag != "Some") { self.fail("Tensor generic functions require an explicit return type"); }
        if (result.tag == "Some") { self.annotation_in(result.children[0], scope, support.table(), true); }
        if (self.error == "") {
            self.generic_funcs.put(node.text, index);
            if (self.tensor_template(index)) {
                self.template_scopes[index] = Scope(env.vars.copy(), env.funcs.copy(), env.aliases.copy(), env.alias_defs.copy(), -1, 0, 0);
            }
        }
    }
    def annotation_expression_type(var self : Self, index : Int, env : Scope) : Int {
        val node = self.tree.nodes[index]; val c = node.children;
        if (node.tag == "EInt") { return 1; }
        if (node.tag == "EFloat") { return 2; }
        if (node.tag == "EDouble") { return 3; }
        if (node.tag == "EBool") { return 4; }
        if (node.tag == "EString") { return 5; }
        if (node.tag == "EUnit") { return 6; }
        if (node.tag == "EVar") { val id = env.vars.find(node.text); if (id >= 0) { return env.vars.items[id].typ; } return -1; }
        if (node.tag == "EUnaryOp") {
            val typ = self.annotation_expression_type(c[0], env);
            if (node.text == "Not" and typ == 4) { return 4; }
            if (node.text == "BitNot" and typ == 1) { return 1; }
            if (node.text == "Neg" and typ >= 1 and typ <= 3) { return typ; }
            return -1;
        }
        if (node.tag == "ETupleLiteral" or node.tag == "EArrayLiteral") {
            val items = self.tree.nodes[c[0]].children; val types = new Array[Int](items.length());
            for (i in 0:items.length()) { types[i] = self.annotation_expression_type(items[i], env); if (types[i] < 0) { return -1; } }
            if (node.tag == "ETupleLiteral") { return self.intern("Tuple", types); }
            if (types.length() == 0) { return -1; }
            for (i in 1:types.length()) { if (not self.equivalent(types[i],types[0])) { return -1; } }
            return self.intern("Array", [types[0]]);
        }
        if (node.tag == "ENewArray") { return self.intern("Array", [self.annotation(c[0], env)]); }
        if (node.tag == "ESubscript" and self.tree.nodes[c[1]].children.length() == 1) {
            val typ = self.annotation_expression_type(c[0], env);
            if (typ >= 0 and self.types.items[typ].tag == "Array") { return self.types.items[typ].children[0]; }
            return -1;
        }
        if (node.tag == "ELambda") {
            val param = self.tree.nodes[c[0]]; val annotation = self.tree.nodes[param.children[1]];
            if (annotation.tag != "Some") { return -1; }
            val typ = self.annotation(annotation.children[0], env); val inner = self.scope(env, -1, env.loop_depth);
            inner.vars.put(Binding(param.text, typ, false, true, false));
            val result = self.annotation_expression_type(c[1], inner);
            if (result < 0) { return -1; }
            return self.function_type([typ], result);
        }
        if (node.tag == "EBinOp") {
            val op = node.text;
            if (op == "Lt" or op == "Le" or op == "Gt" or op == "Ge" or op == "Eq" or op == "Ne" or op == "And" or op == "Or") { return 4; }
            val left = self.annotation_expression_type(c[0], env); val right = self.annotation_expression_type(c[1], env);
            if (left < 0 or right < 0) { return -1; }
            if ((op == "Add" or op == "Sub" or op == "Mul" or op == "Div") and left == right) { return left; }
            if (op == "Mod" and left == 1 and right == 1) { return 1; }
            if (op == "Mod" and left == 5 and self.types.items[right].tag == "Tuple") { return 5; }
            if (op == "GtGt") {
                if (left == 1 and right == 1) { return 1; }
                val a = self.types.items[left]; val b = self.types.items[right];
                if (a.tag == "Func" and b.tag == "Func" and a.children.length() == 2 and b.children.length() == 2 and a.children[1] == b.children[0]) {
                    return self.function_type([a.children[0]], b.children[1]);
                }
            }
            if ((op == "BitAnd" or op == "BitOr" or op == "BitXor" or op == "Shl") and left == 1 and right == 1) { return 1; }
        }
        return -1;
    }
    def annotation_return_type(var self : Self, index : Int, env : Scope) : Int {
        val items = self.tree.nodes[index].children; var result = -1;
        for (i in 0:items.length()) {
            val node = self.tree.nodes[items[i]]; var typ = -1;
            if (node.tag == "SReturn") { typ = self.annotation_expression_type(node.children[0], env); }
            if (node.tag == "SIf") {
                val otherwise = self.tree.nodes[node.children[2]];
                if (otherwise.tag == "Some") {
                    val left = self.annotation_return_type(node.children[1], env); val right = self.annotation_return_type(otherwise.children[0], env);
                    if (left == right) { typ = left; }
                }
            }
            if (node.tag == "SMatch") {
                val cases = self.tree.nodes[node.children[1]].children;
                for (j in 0:cases.length()) {
                    val next = self.annotation_return_type(self.tree.nodes[cases[j]].children[1], env);
                    if (typ >= 0 and next >= 0 and not self.equivalent(typ,next)) { typ = -1; }
                    else { if (typ < 0) { typ = next; } }
                }
            }
            if (result >= 0 and typ >= 0 and not self.equivalent(result,typ)) { result = -1; }
            else { if (result < 0) { result = typ; } }
        }
        return result;
    }
    def generic_type(var self : Self, index : Int, arguments : Array[Int], env : Scope) : Int {
        val node = self.tree.nodes[index]; val generic = self.tree.nodes[node.children[0]].children;
        if (tensor.intrinsic(node.text) >= 0) { return self.tensor_signature(node.text, arguments); }
        var scope = env;
        if (self.tensor_template(index)) { scope = self.tensor_parameter_scope(env, generic, arguments); }
        else { scope = self.parameter_scope(env, generic, arguments); }
        if (self.error != "") { return 0; }
        val params = self.tree.nodes[node.children[1]].children; val types = new Array[Int](params.length());
        val variables = support.bindings();
        for (i in 0:params.length()) {
            val param = self.tree.nodes[params[i]]; types[i] = self.annotation(param.children[1], scope);
            variables.put(Binding(param.text, types[i], false, true, false));
        }
        val result_annotation = self.tree.nodes[node.children[2]]; var result = 6;
        if (result_annotation.tag == "Some") { result = self.annotation(result_annotation.children[0], scope); }
        else {
            val body_scope = Scope(variables, scope.funcs, scope.aliases, scope.alias_defs, -1, 0, 0);
            val inferred = self.annotation_return_type(node.children[3], body_scope);
            if (inferred >= 0) { result = inferred; }
        }
        val typ = self.function_type(types, result); self.require_concrete(typ); return typ;
    }
    def inference_normal(self : Self, typ : Int) : Int {
        var current = typ;
        while (current >= 0 and current < self.type_links.length() and self.type_links[current] >= 0) { current = self.type_links[current]; }
        return current;
    }
    def inference_concrete(self : Self, typ : Int) : Bool {
        val node = self.types.items[typ];
        if (node.tag == "Deferred" or node.tag == "TypeParam" or node.tag == "ConstParam" or node.tag == "ConstPack") { return false; }
        for (i in 0:node.children.length()) { if (not self.inference_concrete(node.children[i])) { return false; } }
        return true;
    }
    def defer_state(var self : Self, id : Int, pattern : Int) : Int {
        val item = self.deferred[id];
        if (item.done) { return self.substitute_type(pattern,item.substitutions); }
        val typ = self.types.node("Deferred","",[pattern]);
        if (typ >= self.type_links.length()) {
            val links = new Array[Int](self.types.count*2+8,-1);
            for (i in 0:self.type_links.length()) { links[i] = self.type_links[i]; }
            self.type_links = links;
        }
        self.method_ids.put("@infer:type:" + ("%d" % (typ,)),id);
        item.states.node("State","",[typ,pattern]); return typ;
    }
    def defer_session(var self : Self, item : inference.Deferred) : Int {
        if (self.deferred_count == self.deferred.length()) {
            val grown = new Array[inference.Deferred](self.deferred_count*2+8,inference.empty());
            for (i in 0:self.deferred_count) { grown[i] = self.deferred[i]; }
            self.deferred = grown;
        }
        val id = self.deferred_count; self.deferred_count += 1; self.deferred[id] = item;
        return self.defer_state(id,item.signature);
    }
    def defer_generic(var self : Self, index : Int, definition : Int, env : Scope) : Int {
        val node = self.tree.nodes[definition]; val params = self.tree.nodes[node.children[0]].children;
        if (tensor.intrinsic(node.text) >= 0) { self.fail("Tensor constructors require explicit type arguments"); return 0; }
        if (self.needs_constants(params) and not self.tensor_template(definition)) {
            self.fail("Function " + node.text + " requires explicit const generic arguments"); return 0;
        }
        val scope = self.generic_scope(env,params,true); val arguments = self.tree.nodes[node.children[1]].children;
        val inputs = new Array[Int](arguments.length()); val variables = scope.vars.copy();
        for (i in 0:arguments.length()) {
            val param = self.tree.nodes[arguments[i]];
            inputs[i] = self.annotation_in(param.children[1],scope,support.table(),self.tensor_template(definition));
            variables.put(Binding(param.text,inputs[i],false,true,false));
        }
        var result = 6; val annotation = self.tree.nodes[node.children[2]];
        if (annotation.tag == "Some") { result = self.annotation_in(annotation.children[0],scope,support.table(),self.tensor_template(definition)); }
        else {
            val body_scope = Scope(variables,scope.funcs,scope.aliases,scope.alias_defs,-1,0,0);
            val inferred = self.annotation_return_type(node.children[3],body_scope);
            if (inferred >= 0) { result = inferred; }
        }
        val signature = self.function_type(inputs,result);
        return self.defer_session(inference.Deferred(definition,index,signature,params,env,support.table(),ast.arena(),ast.arena(),0,false));
    }
    def defer_matmul(var self : Self, owner : Int) : Int {
        val arguments = self.types.items[owner].children;
        val k = self.nominal_type("ConstParam","@matmul:K"); val n = self.nominal_type("ConstParam","@matmul:N");
        val params = [self.syntax_node("IntParam","@matmul:K",new Array[Int](0)),self.syntax_node("IntParam","@matmul:N",new Array[Int](0))];
        val input = self.intern("Tensor",[arguments[0],k,n]);
        val output = self.intern("Tensor",[arguments[0],arguments[1],n]);
        return self.defer_session(inference.Deferred(-1,-1,self.function_type([input],output),params,support.root(),support.table(),ast.arena(),ast.arena(),owner,false));
    }
    def inference_context(var self : Self, typ : Int, expected : Int) : Unit {
        if (self.types.items[typ].tag != "Deferred" or expected <= 0 or not self.inference_concrete(expected)) { return unit; }
        val id = self.method_ids.get("@infer:type:" + ("%d" % (typ,))); val item = self.deferred[id];
        self.collect_substitutions(self.substitute_type(self.types.items[typ].children[0],item.substitutions),expected,item.substitutions);
        self.complete_inference(id);
    }
    def inference_label(self : Self, item : inference.Deferred) : String {
        if (item.definition < 0) { return "Tensor.matmul"; }
        return self.tree.nodes[item.definition].text;
    }
    def complete_inference(var self : Self, id : Int) : Unit {
        val item = self.deferred[id]; if (item.done or self.error != "") { return unit; }
        val arguments = ast.nodes();
        for (i in 0:item.params.length()) {
            val argument = item.substitutions.get(self.tree.nodes[item.params[i]].text);
            if (argument < 0 or not self.inference_concrete(argument)) { return unit; }
            self.append_argument(arguments,self.substitute_type(argument,support.table()));
        }
        item.done = true;
        for (i in 1:item.states.count) {
            val state = item.states.items[i].children;
            val canonical = self.inference_normal(self.substitute_type(state[1],item.substitutions));
            val solved = self.types.items[canonical]; self.type_links[state[0]] = canonical;
            self.types.items[state[0]] = ast.Node(solved.tag,solved.text,solved.children);
        }
        for (i in 1:item.constraints.count) {
            val constraint = item.constraints.items[i].children;
            val expected = self.substitute_type(constraint[0],item.substitutions);
            self.expect(constraint[1],expected,"Type mismatch in call to " + self.inference_label(item));
        }
        if (item.definition < 0) {
            val left = self.types.items[item.owner].children;
            val right_k = item.substitutions.get("@matmul:K"); val left_k = left[2];
            if (self.types.items[left_k].tag == "ConstInt" and self.types.items[right_k].tag == "ConstInt" and not self.equivalent(left_k,right_k)) {
                self.fail("Tensor matmul inner dimension mismatch");
            }
        } else {
            self.generic_type(item.definition,arguments.array(),item.scope);
            if (self.error == "" and self.tensor_template(item.definition)) {
                val name = self.tensor_instance(item.definition,arguments.array(),item.scope);
                self.tree.nodes[item.origin] = ast.Node("EVar",name,new Array[Int](0));
            }
            item.scope = support.root();
        }
    }
    def deferred_argument(self : Self, index : Int, env : Scope) : Bool {
        val node = self.tree.nodes[index];
        if (node.tag == "ELambda") { return self.tree.nodes[self.tree.nodes[node.children[0]].children[1]].tag == "None"; }
        return node.tag == "EVar" and env.vars.find(node.text) < 0 and self.generic_funcs.get(node.text) >= 0;
    }
    def apply_inference(var self : Self, typ : Int, args : Array[Int], env : Scope, expected : Int) : Int {
        val id = self.method_ids.get("@infer:type:" + ("%d" % (typ,))); val item = self.deferred[id];
        var current = self.types.items[typ].children[0];
        val patterns = new Array[Int](args.length());
        for (i in 0:args.length()) {
            current = self.substitute_type(current,item.substitutions);
            val callable = self.types.items[current];
            if (callable.tag != "Func" or callable.children.length() <= 1) { self.fail("Too many arguments in call to " + self.inference_label(item)); return 0; }
            patterns[i] = callable.children[0]; current = self.remaining(current,1);
            val expr = self.tree.nodes[args[i]].children[0];
            if (not self.deferred_argument(expr,env)) {
                val actual = self.infer(expr,env,-1);
                if (self.inference_concrete(actual)) { self.collect_substitutions(patterns[i],actual,item.substitutions); }
            }
        }
        if (args.length() == 0) {
            val callable = self.types.items[current];
            if (callable.tag != "Func" or callable.children.length() != 1) { self.fail("Empty call requires a zero-argument function: " + self.inference_label(item)); return 0; }
            current = callable.children[0];
        }
        if (expected > 0 and self.inference_concrete(expected)) { self.collect_substitutions(self.substitute_type(current,item.substitutions),expected,item.substitutions); }
        for (i in 0:args.length()) {
            val expr = self.tree.nodes[args[i]].children[0]; var context = self.substitute_type(patterns[i],item.substitutions);
            if (not self.inference_concrete(context)) {
                val partial = item.substitutions.copy();
                for (j in 0:item.params.length()) {
                    val param = self.tree.nodes[item.params[j]];
                    if (partial.get(param.text) < 0 and param.tag == "TypeParam") { partial.put(param.text,0); }
                }
                context = self.substitute_type(context,partial);
                if (not self.inference_concrete(context)) { context = -1; }
            }
            val actual = self.infer(expr,env,context);
            if (self.inference_concrete(actual)) { self.collect_substitutions(patterns[i],actual,item.substitutions); }
            item.constraints.node("Constraint","",[patterns[i],actual]);
        }
        val result = self.defer_state(id,current); self.complete_inference(id); return result;
    }
    def finish_inference(var self : Self, env : Scope) : Unit {
        var previous = -1; var completed = 0;
        while (self.error == "" and completed != previous) {
            previous = completed; completed = 0;
            for (i in 0:self.deferred_count) { self.complete_inference(i); if (self.deferred[i].done) { completed += 1; } }
        }
        for (i in 0:self.deferred_count) {
            val item = self.deferred[i];
            if (not item.done) {
                for (j in 0:item.params.length()) {
                    val name = self.tree.nodes[item.params[j]].text; val argument = item.substitutions.get(name);
                    if (argument < 0 or not self.inference_concrete(argument)) {
                        self.fail("Cannot infer generic argument " + name + " for function " + self.inference_label(item)); return unit;
                    }
                }
            }
        }
        if (self.error == "") {
            val substitutions = support.table();
            for (i in 0:self.expression_types.length()) {
                if (self.expression_types[i] >= 0) { self.expression_types[i] = self.substitute_type(self.expression_types[i],substitutions); }
            }
            for (i in 0:env.vars.count) {
                val value = env.vars.items[i];
                env.vars.items[i] = Binding(value.name,self.substitute_type(value.typ,substitutions),value.mutable,value.initialized,value.named_function);
            }
            for (i in 0:self.function_count) {
                val fn = self.functions[i];
                if (fn.result >= 0) { fn.result = self.substitute_type(fn.result,substitutions); }
            }
        }
    }
    def annotation_in(var self : Self, index : Int, env : Scope, expanding : support.IntTable, validating : Bool) : Int {
        if (self.error != "") { return 0; }
        val node = self.tree.nodes[index]; val c = node.children;
        if (node.tag == "TResolvedType") { return self.integer_text(node.text); }
        if (node.tag == "TIntType") { return 1; }
        if (node.tag == "TFloatType") { return 2; }
        if (node.tag == "TDoubleType") { return 3; }
        if (node.tag == "TBoolType") { return 4; }
        if (node.tag == "TStringType") { return 5; }
        if (node.tag == "TUnitType") { return 6; }
        if (node.tag == "TArrayType") { return self.intern("Array", [self.annotation_in(c[0], env, expanding, validating)]); }
        if (node.tag == "TTupleType") {
            val items = self.tree.nodes[c[0]].children; val types = new Array[Int](items.length());
            for (i in 0:items.length()) { types[i] = self.annotation_in(items[i], env, expanding, validating); }
            return self.intern("Tuple", types);
        }
        if (node.tag == "TUnionType") {
            val members = new Array[Int](c.length());
            for (i in 0:c.length()) { members[i] = self.annotation_in(c[i], env, expanding, validating); }
            return self.intern("Union", members);
        }
        if (node.tag == "TFuncType") { return self.function_type([self.annotation_in(c[0], env, expanding, validating)], self.annotation_in(c[1], env, expanding, validating)); }
        if (node.tag == "TNamedType") {
            return self.named_type(node.text, env, expanding, validating);
        }
        if (node.tag == "TAppliedType") {
            val arguments = self.type_arguments(c[0], env, expanding, validating);
            if (self.error != "") { return 0; }
            return self.applied_type(node.text, arguments, env, expanding, validating);
        }
        self.unavailable("type annotation " + node.tag); return 0;
    }
    def checked(var self : Self, index : Int, env : Scope, expected : Int, message : String) : Int {
        val actual = self.infer(index, env, expected);
        if (self.error == "" and not self.same(actual, expected)) { self.fail(message); }
        return actual;
    }
    def variable(var self : Self, name : String, env : Scope) : Int {
        val index = env.vars.find(name);
        if (index < 0) {
            # Tensor specializations are compiler-generated top-level functions.
            # Inference can revisit a rewritten call from another lexical scope.
            if (str.starts_with(name, "@tensor:")) {
                for (i in 0:self.function_count) {
                    if (self.functions[i].name == name) { return self.fn_type(self.functions[i]); }
                }
            }
            if (self.records.get(name) < 0) {
                val ctor = self.find_constructor(name);
                if (ctor >= 0) { return self.constructor_value(ctor, env, new Array[Int](0)); }
            }
            self.fail("Unbound variable: " + name); return 0;
        }
        val binding = env.vars.items[index];
        if (not binding.initialized) { self.fail("Variable used before initialization: " + name); }
        return binding.typ;
    }
    def fn_type(var self : Self, fn : Function) : Int {
        var result = fn.declared;
        if (result < 0) { result = fn.result; }
        if (result < 0) {
            result = 6;
            if (fn.has_return) { result = 0; }
        }
        return self.function_type(fn.params, result);
    }
    def call(var self : Self, index : Int, env : Scope, expected : Int) : Int {
        val node = self.tree.nodes[index]; val callee = self.tree.nodes[node.children[0]];
        val args = self.tree.nodes[node.children[1]].children;
        var label = "<callable>"; var fn_id = -1;
        if (callee.tag == "EVar") {
            label = callee.text; val binding = env.vars.find(label);
            if (binding >= 0 and env.vars.items[binding].named_function) { fn_id = env.funcs.get(label); }
        }
        if (callee.tag == "EVar" and label != "cvtInt" and label != "cvtFloat" and label != "cvtDouble") {
            val ctor = self.find_constructor(label);
            if (ctor >= 0 and env.vars.find(label) < 0 and fn_id < 0) { return self.variant_construct(ctor, args, env, new Array[Int](0)); }
            if (self.records.get(label) >= 0 and env.vars.find(label) < 0) { return self.construct(label, args, env, new Array[Int](0)); }
        }
        if (callee.tag == "ESubscript") {
            val base = self.tree.nodes[callee.children[0]];
            if (base.tag == "EVar") {
                val ctor = self.find_constructor(base.text);
                if ((self.records.get(base.text) >= 0 or ctor >= 0) and env.vars.find(base.text) < 0) {
                    val arguments = self.expression_type_arguments(callee.children[1], env);
                    if (self.error != "") { return 0; }
                    if (self.records.get(base.text) >= 0) { return self.construct(base.text, args, env, arguments); }
                    return self.variant_construct(ctor, args, env, arguments);
                }
            }
        }
        for (i in 0:args.length()) {
            if (self.tree.nodes[args[i]].tag != "PositionalArg") { self.fail("Named arguments are only supported for record constructors"); return 0; }
        }
        if (callee.tag == "EVar" and (label == "cvtInt" or label == "cvtFloat" or label == "cvtDouble")) {
            if (args.length() != 1) { self.fail("Conversion function " + label + " expects 1 argument"); return 0; }
            val arg = self.infer(self.tree.nodes[args[0]].children[0], env, -1);
            if (not self.numeric(arg)) { self.fail("Expected numeric type"); }
            if (label == "cvtInt") { return 1; }
            if (label == "cvtFloat") { return 2; }
            return 3;
        }
        var typ = 0;
        if (fn_id >= 0) {
            val fn = self.functions[fn_id];
            if (fn.checking and fn.declared < 0) { self.fail("Recursive function " + label + " requires an explicit return type"); return 0; }
            typ = self.fn_type(fn); self.expression_types[node.children[0]] = typ;
        } else {
            typ = self.infer(node.children[0], env, -1);
        }
        if (self.types.items[typ].tag == "Deferred") { return self.apply_inference(typ,args,env,expected); }
        if (self.types.items[typ].tag != "Func") { self.fail("Cannot call non-function value: " + label); return 0; }
        if (args.length() == 0) {
            if (self.types.items[typ].children.length() != 1) { self.fail("Empty call requires a zero-argument function: " + label); return 0; }
            return self.types.items[typ].children[0];
        }
        for (i in 0:args.length()) {
            val function = self.types.items[typ];
            if (function.tag != "Func") { self.fail("Too many arguments in call to " + label); return 0; }
            if (function.children.length() == 1) { self.fail("Zero-argument function requires an explicit empty call: " + label); return 0; }
            self.checked(self.tree.nodes[args[i]].children[0], env, function.children[0], "Type mismatch in call to " + label);
            typ = self.remaining(typ, 1);
        }
        return typ;
    }
    def resolved(var self : Self, index : Int, typ : Int) : Int {
        val normal = self.substitute_type(typ,NO_SUBSTITUTIONS); self.expression_types[index] = normal; return normal;
    }
    def infer(var self : Self, index : Int, env : Scope, expected : Int) : Int {
        if (self.error != "") { return 0; }
        val node = self.tree.nodes[index]; val tag = node.tag; val c = node.children;
        if (tag == "ETensorIntrinsic") { return self.resolved(index, self.annotation(c[0], env)); }
        if (tag == "EInt") { return self.resolved(index, 1); }
        if (tag == "EFloat") { return self.resolved(index, 2); }
        if (tag == "EDouble") { return self.resolved(index, 3); }
        if (tag == "EBool") { return self.resolved(index, 4); }
        if (tag == "EString") { return self.resolved(index, 5); }
        if (tag == "EUnit") { return self.resolved(index, 6); }
        if (tag == "EVar") {
            var typ = self.expression_types[index]; val generic = self.generic_funcs.get(node.text);
            if (generic >= 0 and env.vars.find(node.text) < 0) {
                if (typ < 0) { typ = self.defer_generic(index,generic,env); }
            } else { typ = self.variable(node.text,env); }
            self.inference_context(typ,expected); return self.resolved(index,typ);
        }
        if (tag == "ECall") { return self.resolved(index, self.call(index, env, expected)); }
        if (tag == "EBinOp") { return self.resolved(index, self.binary(index, env)); }
        if (tag == "ELambda") { return self.resolved(index, self.lambda(index, env, expected)); }
        if (tag == "EConditional") {
            self.expect(self.infer(c[0],env,-1),4,"Conditional expression requires a Bool condition");
            val selected = self.infer(c[1],env,expected);
            if (expected >= 0) { self.expect(selected,expected,"Conditional branch does not match the expected type"); }
            var alternative_expected = expected; if (alternative_expected < 0) { alternative_expected = selected; }
            val alternative = self.infer(c[2],env,alternative_expected);
            if (expected >= 0) { self.expect(alternative,expected,"Conditional branch does not match the expected type"); }
            if (expected > 0) { return self.resolved(index,expected); }
            # Without a contextual type, do not infer a common trait or widen
            # one branch into the other. Preserve existing Unknown compatibility.
            if (not self.equivalent(selected,alternative) and selected != 0 and alternative != 0) { self.fail("Conditional branches must have the same type"); }
            return self.resolved(index,selected);
        }
        if (tag == "EUnaryOp") {
            var result = self.infer(c[0], env, -1);
            if (node.text == "BitNot" and (self.types.items[result].tag == "Record" or self.types.items[result].tag == "Variant" or self.types.items[result].tag == "Trait")) {
                val method = self.types.items[self.method_type(result, "__invert__", env)];
                if (method.tag != "Func" or method.children.length() != 1) {
                    self.fail("Operator overload __invert__ must not take arguments besides self"); return 0;
                }
                return self.resolved(index, method.children[0]);
            }
            if (node.text == "Not") { self.expect(result, 4, "Expected boolean type"); result = 4; }
            if (node.text == "BitNot") { self.expect(result, 1, "Expected integer type"); result = 1; }
            if (node.text == "Neg" and not self.numeric(result)) { self.fail("Expected numeric type"); }
            return self.resolved(index, result);
        }
        if (tag == "ETupleLiteral" or tag == "EArrayLiteral") {
            val items = self.tree.nodes[c[0]].children; val types = new Array[Int](items.length());
            if (expected > 0 and self.new_relation(expected)) {
                val target = self.types.items[expected];
                if ((tag == "EArrayLiteral" and target.tag == "Array") or (tag == "ETupleLiteral" and target.tag == "Tuple" and target.children.length() == items.length())) {
                    for (i in 0:items.length()) {
                        var element = target.children[0]; if (target.tag == "Tuple") { element = target.children[i]; }
                        self.checked(items[i], env, element, "Type mismatch in contextual literal element");
                    }
                    return self.resolved(index, expected);
                }
            }
            for (i in 0:items.length()) { types[i] = self.infer(items[i], env, -1); }
            if (tag == "ETupleLiteral") { return self.resolved(index, self.intern("Tuple", types)); }
            if (items.length() == 0) { self.fail("Array literal cannot be empty"); return 0; }
            for (i in 1:items.length()) { if (not self.equivalent(types[i],types[0])) { self.fail("Array literal elements must have the same type"); } }
            return self.resolved(index, self.intern("Array", [types[0]]));
        }
        if (tag == "ENewArray") {
            val element = self.annotation(c[0], env);
            self.expect(self.infer(c[1], env, -1), 1, "Expected integer type");
            val init = self.tree.nodes[c[2]];
            if (init.tag == "Some") {
                self.expect(self.infer(init.children[0], env, -1), element, "Type mismatch in array initializer");
            }
            else {
                val element_tag = self.types.items[element].tag;
                if (element == 0 or element_tag == "Tuple" or element_tag == "Func" or element_tag == "Iterator" or element_tag == "Record" or element_tag == "Variant" or element_tag == "Trait" or element_tag == "Union" or element_tag == "Enum" or element_tag == "EnumCase" or element_tag == "Tensor") {
                    self.fail("Array element type requires a default value");
                }
            }
            return self.resolved(index, self.intern("Array", [element]));
        }
        if (tag == "ESubscript") {
            val callee = self.tree.nodes[c[0]];
            if (callee.tag == "EVar") {
                val generic = self.generic_funcs.get(callee.text);
                if (generic >= 0 and env.vars.find(callee.text) < 0) {
                    val arguments = self.expression_type_arguments(c[1], env);
                    val typ = self.generic_type(generic, arguments, env);
                    if (self.error == "" and self.tensor_template(generic) ) {
                        val name = self.tensor_instance(generic, arguments, env);
                        self.tree.nodes[index] = ast.Node("EVar", name, new Array[Int](0));
                    }
                    return self.resolved(index, typ);
                }
                val ctor = self.find_constructor(callee.text);
                if (ctor >= 0 and env.vars.find(callee.text) < 0) { return self.resolved(index, self.constructor_value(ctor, env, self.expression_type_arguments(c[1], env))); }
            }
            val indices = self.tree.nodes[c[1]].children;
            if (indices.length() != 1) { self.fail("Array access expects exactly one index"); return 0; }
            self.expect(self.infer(indices[0], env, -1), 1, "Expected integer type");
            val base = self.infer(c[0], env, -1);
            if (base == 0) { return self.resolved(index, 0); }
            if (self.types.items[base].tag != "Array") { self.fail("Expected array value"); return 0; }
            return self.resolved(index, self.types.items[base].children[0]);
        }
        if (tag == "EFieldAccess") {
            val cached = self.expression_types[index];
            if (cached >= 0 and self.method_ids.get("@infer:type:" + ("%d" % (cached,))) >= 0) {
                self.inference_context(cached,expected); return cached;
            }
            val base = self.infer(c[0], env, -1); val typ = self.types.items[base];
            if (base == 0) { return self.resolved(index, 0); }
            if (typ.tag == "Record") {
                val field = self.field(base, node.text);
                if (field >= 0) { return self.resolved(index, self.annotation(self.tree.nodes[field].children[1], self.record_scope(base, env))); }
            }
            val method = self.method_type(base,node.text,env); self.inference_context(method,expected);
            return self.resolved(index,method);
        }
        self.unavailable("expression " + tag); return 0;
    }
    def lambda(var self : Self, index : Int, env : Scope, expected : Int) : Int {
        val node = self.tree.nodes[index]; val param = self.tree.nodes[node.children[0]];
        val annotation = self.tree.nodes[param.children[1]];
        var typ = -1; var body_expected = -1;
        if (expected >= 0 and self.types.items[expected].tag == "Func" and self.types.items[expected].children.length() > 1) {
            body_expected = self.remaining(expected, 1);
        }
        if (annotation.tag == "Some") { typ = self.annotation(annotation.children[0], env); }
        else {
            if (expected >= 0 and self.types.items[expected].tag == "Func" and self.types.items[expected].children.length() > 1) {
                typ = self.types.items[expected].children[0]; body_expected = self.remaining(expected, 1);
            } else { self.fail("Cannot infer parameter type of lambda parameter " + param.text); return 0; }
        }
        val inner = self.scope(env, -1, env.loop_depth);
        inner.vars.put(Binding(param.text, typ, self.tree.nodes[param.children[0]].tag == "Mutable", true, false));
        val body = self.infer(node.children[1], inner, body_expected);
        if (body_expected >= 0) { self.expect(body, body_expected, "Type mismatch in lambda"); }
        return self.function_type([typ], body);
    }
    def numeric_pair(var self : Self, left : Int, right : Int) : Int {
        if (not self.numeric(left) or not self.numeric(right)) { self.fail("Expected numeric type"); return 0; }
        if (left != 0 and right != 0 and left != right) { self.fail("Numeric operands must have the same type"); }
        if (left == 0) { return right; }
        return left;
    }
    def binary(var self : Self, index : Int, env : Scope) : Int {
        val node = self.tree.nodes[index]; val op = node.text;
        val left = self.infer(node.children[0], env, -1); val right = self.infer(node.children[1], env, -1);
        if (op == "Pipe" and self.types.items[right].tag == "Deferred") {
            val arg = self.syntax_node("PositionalArg","",[node.children[0]]);
            return self.apply_inference(right,[arg],env,-1);
        }
        return self.binary_types(op, left, right, env);
    }
    def binary_types(var self : Self, op : String, left : Int, right : Int, env : Scope) : Int {
        if (op == "Add" and (self.types.items[left].tag == "Tensor" or self.types.items[right].tag == "Tensor")) {
            return self.tensor_add_type(left, right);
        }
        val method_name = support.binary_method(op);
        var overload = method_name != "";
        if ((op == "Eq" or op == "Ne") and self.types.items[left].tag != "Trait" and self.method_ids.get(self.types.items[left].text + "\n" + method_name) < 0) { overload = false; }
        if ((self.types.items[left].tag == "Record" or self.types.items[left].tag == "Variant" or self.types.items[left].tag == "Trait") and overload) {
            val method = self.types.items[self.method_type(left, method_name, env)];
            if (method.tag != "Func" or method.children.length() != 2) {
                self.fail("Operator overload " + method_name + " must take exactly one argument besides self"); return 0;
            }
            self.expect(right, method.children[0], "Type mismatch in operator overload " + method_name);
            return method.children[1];
        }
        if (op == "And" or op == "Or") {
            self.expect(left, 4, "Expected boolean type"); self.expect(right, 4, "Expected boolean type"); return 4;
        }
        if (op == "Eq" or op == "Ne") {
            if (self.types.items[left].tag == "Union" or self.types.items[right].tag == "Union") { self.fail("Equality on union values requires a concrete member type"); return 4; }
            if (not self.equivalent(left,right) and left != 0 and right != 0) { self.fail("Expected both sides of == to have the same type"); }
            return 4;
        }
        if (op == "Lt" or op == "Le" or op == "Gt" or op == "Ge") { self.numeric_pair(left, right); return 4; }
        if (op == "Pipe") {
            val fn = self.types.items[right];
            if (fn.tag != "Func" or fn.children.length() <= 1) { self.fail("Expected a function accepting an argument in |>"); return 0; }
            self.expect(left, fn.children[0], "Type mismatch in |> operator"); return self.remaining(right, 1);
        }
        if (op == "GtGt" and (self.types.items[left].tag == "Func" or self.types.items[right].tag == "Func")) {
            val a = self.types.items[left]; val b = self.types.items[right];
            if (a.tag != "Func" or b.tag != "Func" or a.children.length() <= 1 or b.children.length() <= 1) {
                self.fail("Function composition expects two callable values"); return 0;
            }
            self.expect(self.remaining(left, 1), b.children[0], "Type mismatch in >> operator");
            return self.function_type([a.children[0]], self.remaining(right, 1));
        }
        if (op == "Add") {
            if ((left == 5 and self.same(right, 5)) or (right == 5 and self.same(left, 5))) { return 5; }
            if (left == 5 or right == 5) { self.fail("Operands to + must both be numeric or both be strings"); return 0; }
            return self.numeric_pair(left, right);
        }
        if (op == "Mod") {
            if (left == 0 and right == 0) { return 0; }
            if (self.same(left, 1) and self.same(right, 1)) { return 1; }
            if (self.same(left, 5) and (right == 0 or self.types.items[right].tag == "Tuple")) { return 5; }
            self.fail("Operands to % must both be Int or be String and Tuple"); return 0;
        }
        if (op == "BitAnd" or op == "BitOr" or op == "BitXor" or op == "Shl" or op == "GtGt") {
            if (not self.same(left, 1) or not self.same(right, 1)) { self.fail("Bitwise operands must both be Int"); }
            return 1;
        }
        return self.numeric_pair(left, right);
    }
    def tensor_add_type(var self : Self, left : Int, right : Int) : Int {
        val a = self.types.items[left]; val b = self.types.items[right];
        if (a.tag != "Tensor" or b.tag != "Tensor") { self.fail("Tensor addition requires two Tensor operands"); return 0; }
        if (not self.equivalent(a.children[0], b.children[0])) { self.fail("Tensor addition dtype mismatch"); return 0; }
        val scalar = tensor.scalar(self.types.items[a.children[0]].text);
        if (scalar != 1 and scalar != 2 and scalar != 3) { self.fail("Tensor addition requires F32, F64 or I64"); return 0; }
        var count = a.children.length(); if (b.children.length() > count) { count = b.children.length(); }
        val dimensions = new Array[Int](count); dimensions[0] = a.children[0];
        val one = self.nominal_type("ConstInt", "1");
        val dynamic = self.intern("DynDim", new Array[Int](0));
        for (i in 1:count) {
            var x = one; var y = one;
            if (i >= count-a.children.length()+1) { x = a.children[i-(count-a.children.length())]; }
            if (i >= count-b.children.length()+1) { y = b.children[i-(count-b.children.length())]; }
            if (self.equivalent(x, y)) { dimensions[i] = x; }
            else { if (self.equivalent(x, one)) { dimensions[i] = y; }
            else { if (self.equivalent(y, one)) { dimensions[i] = x; }
            else {
                val xt = self.types.items[x]; val yt = self.types.items[y];
                if (xt.tag == "ConstInt" and yt.tag == "ConstInt") { self.fail("Tensor addition broadcast dimension mismatch"); return 0; }
                dimensions[i] = dynamic;
                if (xt.tag == "ConstInt") { dimensions[i] = x; }
                if (yt.tag == "ConstInt") { dimensions[i] = y; }
            } } }
        }
        return self.intern("Tensor", dimensions);
    }
    def restrict(self : Self, outer : Scope, inner : Scope) : Scope {
        var vars = support.bindings(); var funcs = support.table();
        if (support.prefix_binding_names_match(outer.vars, inner.vars)) {
            vars = support.prefix_bindings(inner.vars, outer.vars.count);
        } else {
            for (i in 0:outer.vars.count) {
                val name = outer.vars.items[i].name; val found = inner.vars.find(name);
                if (found >= 0) { vars.put(inner.vars.items[found]); }
            }
        }
        if (support.prefix_table_keys_match(outer.funcs, inner.funcs)) {
            funcs = support.prefix_table(inner.funcs, outer.funcs.count);
        } else {
            for (i in 0:outer.funcs.count) {
                val name = outer.funcs.keys[i]; val fn = inner.funcs.get(name);
                if (fn >= 0) { funcs.put(name, fn); }
            }
        }
        return Scope(vars, funcs, outer.aliases, outer.alias_defs, outer.function_id, outer.loop_depth, outer.depth);
    }
    def block(var self : Self, index : Int, env : Scope) : Scope {
        val inner = self.scope(env, env.function_id, env.loop_depth);
        val result = self.restrict(env, self.program(index, inner));
        if (self.checking_method) {
            val statements = self.tree.nodes[index].children;
            for (i in 0:statements.length()) {
                val declaration = self.tree.nodes[statements[i]];
                if (declaration.tag == "SVar" or declaration.tag == "SDef") {
                    val original = env.vars.find(declaration.text);
                    if (original >= 0) { result.vars.put(env.vars.items[original]); }
                    val function_id = env.funcs.get(declaration.text);
                    if (function_id >= 0) { result.funcs.put(declaration.text,function_id); }
                }
            }
        }
        return result;
    }
    def merge(var self : Self, left : Scope, right : Scope) : Scope {
        val vars = left.vars.copy();
        var common = 0;
        while (common < left.vars.count and common < right.vars.count
            and left.vars.items[common].name == right.vars.items[common].name) {
            common = common + 1;
        }
        for (i in 0:common) {
            val a = left.vars.items[i]; val b = right.vars.items[i];
            if (not self.equivalent(a.typ,b.typ) or a.mutable != b.mutable) { self.fail("Inconsistent binding state for " + b.name); }
            vars.items[i] = Binding(a.name, a.typ, a.mutable, a.initialized and b.initialized, a.named_function and b.named_function);
        }
        for (i in common:right.vars.count) {
            val b = right.vars.items[i]; val found = vars.find(b.name);
            if (found < 0) { vars.put(b); }
            else {
                val a = vars.items[found];
                if (not self.equivalent(a.typ,b.typ) or a.mutable != b.mutable) { self.fail("Inconsistent binding state for " + b.name); }
                vars.put(Binding(a.name, a.typ, a.mutable, a.initialized and b.initialized, a.named_function and b.named_function));
            }
        }
        return Scope(vars, self.merge_functions(left, right), left.aliases, left.alias_defs, left.function_id, left.loop_depth, left.depth);
    }
    def match_cases(var self : Self, owner : Int, cases : Array[Int], env : Scope) : Scope {
        if (self.error != "" or owner == 0) { return env; }
        val typ = self.types.items[owner];
        var owner_name = typ.text;
        if (typ.tag == "EnumCase") { owner_name = self.enum_owner(typ.text); }
        if (typ.tag != "Record" and typ.tag != "Variant" and typ.tag != "Enum" and typ.tag != "EnumCase") { self.fail("match expects a variant or record value"); return env; }
        val seen = support.table(); val branches = new Array[Scope](cases.length(), env);
        val order = new Array[Int](cases.length());
        for (i in 0:cases.length()) {
            val branch = self.tree.nodes[cases[i]]; val pattern = self.tree.nodes[branch.children[0]];
            if (seen.get(pattern.text) >= 0) { self.fail("Duplicate match case for constructor " + pattern.text); return env; }
            seen.put(pattern.text, i); order[i] = i;
            var fields = new Array[Int](0);
            if (typ.tag == "Record") {
                if (pattern.text != typ.text) { self.fail("Record pattern " + pattern.text + " does not match record type " + typ.text); return env; }
                fields = self.record_fields(typ.text);
            } else {
                val ctor = self.find_constructor(pattern.text);
                if (ctor == -2) { self.fail("Ambiguous constructor name: " + pattern.text); return env; }
                if (ctor < 0) { self.fail("Unbound constructor: " + pattern.text); return env; }
                if (typ.tag == "EnumCase" and self.constructors.items[ctor].text != typ.text) { self.fail("Constructor does not match enum case type " + typ.text); return env; }
                if (self.constructors.items[ctor].tag != owner_name) {
                    self.fail("Constructor " + pattern.text + " does not belong to variant type " + typ.text); return env;
                }
                fields = self.constructor_fields(ctor);
            }
            val bindings = self.tree.nodes[pattern.children[0]].children; val names = support.table();
            var field_scope = env;
            if (typ.tag == "Record") { field_scope = self.record_scope(owner, env); }
            else {
                val definition = self.tree.nodes[self.variants.get(owner_name)];
                field_scope = self.parameter_scope(env, self.tree.nodes[definition.children[0]].children, typ.children);
            }
            val vars = env.vars.copy();
            for (j in 0:bindings.length()) {
                val binding = self.tree.nodes[bindings[j]]; val name = self.tree.nodes[binding.children[0]].text;
                if (names.get(name) >= 0) { self.fail("Duplicate pattern binding: " + name); return env; }
                names.put(name, j);
                val field = self.find_field(fields, binding.text);
                if (field < 0) { self.fail("Unknown field " + binding.text + " in pattern for constructor " + pattern.text); return env; }
                vars.put(Binding(name, self.annotation(self.tree.nodes[field].children[1], field_scope), false, true, false));
            }
            val pattern_scope = Scope(vars, env.funcs, env.aliases, env.alias_defs, env.function_id, env.loop_depth, env.depth);
            branches[i] = self.block(branch.children[1], pattern_scope);
            # Deferred methods see the final global environment. Their local
            # pattern bindings must not replace outer bindings during merges.
            if (self.checking_method) {
                for (j in 0:bindings.length()) {
                    val binding = self.tree.nodes[bindings[j]];
                    val name = self.tree.nodes[binding.children[0]].text;
                    val original = env.vars.find(name);
                    if (original >= 0) { branches[i].vars.put(env.vars.items[original]); }
                }
            }
            var j = i;
            while (j > 0 and support.before(pattern.text, self.tree.nodes[self.tree.nodes[cases[order[j-1]]].children[0]].text)) {
                order[j] = order[j-1]; j = j - 1;
            }
            order[j] = i;
        }
        if (typ.tag == "Record") {
            if (seen.get(typ.text) < 0) { self.fail("Non-exhaustive match for record type " + typ.text); }
        } else {
            val constructors = self.tree.nodes[self.tree.nodes[self.variants.get(owner_name)].children[1]].children;
            for (i in 0:constructors.length()) {
                val name = self.tree.nodes[constructors[i]].text;
                if ((typ.tag != "EnumCase" or name == typ.text) and seen.get(name) < 0) { self.fail("Non-exhaustive match for variant type " + typ.text + ": missing " + name); }
            }
        }
        # Preserve the golden's merge with the incoming context, including its
        # initialization and pattern-binding behavior, independently per branch.
        var result = env;
        for (i in 0:cases.length()) { if (self.error == "") { result = self.merge(result, branches[order[i]]); } }
        return result;
    }
    def define_named(var self : Self, index : Int, env : Scope, external : Bool, name : String) : Scope {
        val node = self.tree.nodes[index]; val c = node.children;
        val params = self.tree.nodes[c[0]].children;
        val types = new Array[Int](params.length()); val names = new Array[String](params.length());
        for (i in 0:params.length()) {
            val param = self.tree.nodes[params[i]]; names[i] = param.text;
            for (j in 0:i) { if (names[j] == param.text) { self.fail("Duplicate parameter in function " + name + ": " + param.text); } }
            types[i] = self.annotation(param.children[1], env);
        }
        var declared = -1;
        if (external) {
            if (env.depth != 0) { self.fail("Extern functions are only supported at top level"); }
            declared = self.annotation(c[1], env);
        } else {
            val annotation = self.tree.nodes[c[1]];
            if (annotation.tag == "Some") { declared = self.annotation(annotation.children[0], env); }
        }
        var fn = Function(name, types, declared, -1, false, not external);
        var id = self.add_function(fn);
        if (not external) {
            val inner = self.scope(env, id, env.loop_depth);
            inner.funcs.put(name, id);
            inner.vars.put(Binding(name, self.fn_type(fn), false, true, true));
            for (i in 0:params.length()) {
                val param = self.tree.nodes[params[i]];
                inner.vars.put(Binding(param.text, types[i], self.tree.nodes[param.children[0]].tag == "Mutable", true, false));
            }
            val body = self.program(c[2], inner);
            id = body.funcs.get(name); fn = self.functions[id];
            if (not fn.has_return) {
                if (fn.declared >= 0 and fn.declared != 6) { self.fail("Return type mismatch in function " + name); }
                fn.result = 6;
            }
            fn.checking = false;
        }
        env.funcs.put(name, id); env.vars.put(Binding(name, self.fn_type(fn), false, true, true)); return env;
    }
    def stmt(var self : Self, index : Int, env : Scope) : Scope {
        if (self.error != "") { return env; }
        val node = self.tree.nodes[index]; val tag = node.tag; val c = node.children;
        val reserved_tensor = node.text == "Tensor" or (str.starts_with(node.text, "__mod_") and str.ends_with(node.text, "__Tensor"));
        if (reserved_tensor and (tag == "SRecordDef" or tag == "SVariantDef" or tag == "SEnumDef" or tag == "STypeAlias" or tag == "STraitDef")) { self.fail("Tensor is a reserved builtin type"); return env; }
        if (tag == "SRecordDef") { self.record_definition(index, env); return env; }
        if (tag == "SVariantDef" or tag == "SEnumDef") { self.variant_definition(index, env); return env; }
        if (tag == "SImplementDef") { self.implementation(index, env); return env; }
        if (tag == "STraitDef") { self.trait_definition(index, env); return env; }
        if (tag == "STraitImplementDef") { self.trait_implementation(index, env); return env; }
        if (tag == "SGenericDef") { self.generic_definition(index, env); return env; }
        if (tag == "SMatch") {
            return self.match_cases(self.infer(c[0], env, -1), self.tree.nodes[c[1]].children, env);
        }
        if (tag == "STypeAlias") {
            if (self.enum_name(node.text) or self.enum_owner(node.text) != "") { self.fail("Cannot redefine enum type: " + node.text); return env; }
            if (env.depth != 0) { self.fail("Type aliases are only supported at top level"); return env; }
            val params = self.tree.nodes[c[0]].children;
            val validation = self.generic_scope(env, params, self.tensor_template(index));
            self.annotation_in(c[1], validation, support.table(), true);
            if (self.error == "") { env.alias_defs.put(node.text, index); }
            return env;
        }
        if (tag == "SDef") { return self.define_named(index, env, false, node.text); }
        if (tag == "SExternDef") { return self.define_named(index, env, true, node.text); }
        if (tag == "SStubVar") {
            val annotation = self.tree.nodes[c[1]];
            var typ = 0;
            if (annotation.tag == "Some") { typ = self.annotation(annotation.children[0], env); }
            env.vars.put(Binding(node.text, typ, self.tree.nodes[c[0]].tag == "Mutable", true, false));
            return env;
        }
        if (tag == "SVar") {
            val annotation = self.tree.nodes[c[1]]; val value = self.tree.nodes[c[2]];
            val mutable = self.tree.nodes[c[0]].tag == "Mutable"; var typ = -1;
            if (annotation.tag == "Some") { typ = self.annotation(annotation.children[0], env); }
            if (value.tag == "Some") {
                if (typ < 0) { typ = self.infer(value.children[0], env, -1); }
                else { self.checked(value.children[0], env, typ, "Type mismatch in variable declaration for " + node.text); }
            } else {
                if (not mutable) { self.fail("Immutable variable requires an initializer: " + node.text); }
                if (typ < 0) { self.fail("Variable declaration requires a type annotation: " + node.text); typ = 0; }
            }
            env.vars.put(Binding(node.text, typ, mutable, value.tag == "Some", false)); return env;
        }
        if (tag == "SAssign") {
            val index = env.vars.find(node.text);
            if (index < 0) { self.fail("Unbound variable: " + node.text); return env; }
            val binding = env.vars.items[index];
            if (not binding.mutable) { self.fail("Cannot reassign immutable variable: " + node.text); return env; }
            self.checked(c[0], env, binding.typ, "Type mismatch in assignment to " + node.text);
            env.vars.put(Binding(binding.name, binding.typ, binding.mutable, true, binding.named_function)); return env;
        }
        if (tag == "SCompoundAssign") {
            val target = self.tree.nodes[c[0]];
            if (target.tag == "EVar") {
                val id = env.vars.find(target.text);
                if (id < 0) { self.fail("Unbound variable: " + target.text); return env; }
                val binding = env.vars.items[id];
                if (not binding.mutable) { self.fail("Cannot reassign immutable variable: " + target.text); return env; }
            }
            val left = self.infer(c[0], env, -1);
            if (self.error != "") { return env; }
            if (target.tag == "EFieldAccess") {
                val owner = self.infer(target.children[0], env, -1);
                if (self.types.items[owner].tag != "Record") { self.fail("Field assignment expects a record value"); return env; }
                val field = self.field(owner, target.text);
                if (field < 0) { self.fail("Unknown field " + target.text); return env; }
                if (self.tree.nodes[self.tree.nodes[field].children[0]].tag != "Mutable") {
                    self.fail("Cannot assign to immutable field " + target.text); return env;
                }
            }
            val right = self.infer(c[1], env, -1);
            val result = self.binary_types(node.text, left, right, env);
            self.expect(result, left, "Type mismatch in compound assignment"); return env;
        }
        if (tag == "SSubscriptAssign") {
            val base = self.infer(c[0], env, -1);
            val subscript = self.infer(c[1], env, -1); val value = self.infer(c[2], env, -1);
            if (base == 0) { return env; }
            if (self.types.items[base].tag == "Record" or self.types.items[base].tag == "Variant" or self.types.items[base].tag == "Trait") {
                val method = self.types.items[self.method_type(base, "__setitem__", env)];
                if (method.tag != "Func" or method.children.length() != 3) {
                    self.fail("Method __setitem__ must take index and value arguments"); return env;
                }
                self.expect(subscript, method.children[0], "Type mismatch in subscript assignment index");
                self.expect(value, method.children[1], "Type mismatch in subscript assignment value"); return env;
            }
            self.expect(subscript, 1, "Expected integer type");
            if (self.types.items[base].tag != "Array") { self.fail("Expected subscriptable value"); return env; }
            self.expect(value, self.types.items[base].children[0], "Type mismatch in array assignment"); return env;
        }
        if (tag == "SFieldAssign") {
            val owner = self.infer(c[0], env, -1);
            if (owner == 0) { return env; }
            if (self.types.items[owner].tag != "Record") { self.fail("Field assignment expects a record value"); return env; }
            val field = self.field(owner, node.text);
            if (field < 0) { self.fail("Unknown field " + node.text); return env; }
            val field_node = self.tree.nodes[field];
            if (self.tree.nodes[field_node.children[0]].tag != "Mutable") { self.fail("Cannot assign to immutable field " + node.text); return env; }
            self.checked(c[1], env, self.annotation(field_node.children[1], self.record_scope(owner, env)), "Type mismatch in assignment to field " + node.text); return env;
        }
        if (tag == "SPrint" or tag == "SExpr") { self.infer(c[0], env, -1); return env; }
        if (tag == "SCall") { self.call(index, env); return env; }
        if (tag == "SReturn") {
            if (env.function_id < 0) { self.fail("return can only appear inside a function"); return env; }
            val name = self.functions[env.function_id].name;
            val fn = self.functions[env.funcs.get(name)]; var expected = fn.declared;
            if (expected < 0) { expected = fn.result; }
            val actual = self.infer(c[0], env, expected);
            if (expected >= 0) { self.expect(actual, expected, "Return type mismatch in function " + fn.name); }
            if (fn.declared >= 0) { fn.result = fn.declared; }
            else { if (actual != 0) {
                if (fn.result >= 0 and not self.equivalent(fn.result,actual)) { self.fail("Inconsistent return types in function " + fn.name); }
                fn.result = actual;
            } }
            fn.has_return = true; return env;
        }
        if (tag == "SIf") {
            self.expect(self.infer(c[0], env, -1), 4, "Expected boolean type");
            val left = self.block(c[1], env); var right = env;
            val otherwise = self.tree.nodes[c[2]];
            if (otherwise.tag == "Some") { right = self.block(otherwise.children[0], env); }
            return self.merge(left, right);
        }
        if (tag == "SWhile") {
            self.expect(self.infer(c[0], env, -1), 4, "Expected boolean type");
            val inner = self.scope(env, env.function_id, env.loop_depth + 1);
            val body = self.restrict(env, self.program(c[1], inner));
            return Scope(env.vars, self.merge_functions(env, body), env.aliases, env.alias_defs, env.function_id, env.loop_depth, env.depth);
        }
        if (tag == "SFor") {
            val iterable = self.tree.nodes[c[0]]; var typ = 1;
            if (iterable.tag == "ForRange") {
                self.expect(self.infer(iterable.children[0], env, -1), 1, "Expected integer type");
                self.expect(self.infer(iterable.children[1], env, -1), 1, "Expected integer type");
                val step = self.tree.nodes[iterable.children[2]];
                if (step.tag == "Some") { self.expect(self.infer(step.children[0], env, -1), 1, "Expected integer type"); }
            } else {
                val value = self.infer(iterable.children[0], env, -1);
                val iterator = self.protocol(value, "iter", env);
                self.expect(self.protocol(iterator, "has_next", env), 4, "Expected boolean type");
                typ = self.protocol(iterator, "next", env);
            }
            val inner = self.scope(env, env.function_id, env.loop_depth + 1);
            inner.vars.put(Binding(node.text, typ, false, true, false));
            val body = self.restrict(env, self.program(c[1], inner));
            return Scope(env.vars, self.merge_functions(env, body), env.aliases, env.alias_defs, env.function_id, env.loop_depth, env.depth);
        }
        if (tag == "SBreak" or tag == "SContinue") {
            if (env.loop_depth <= 0) { self.fail(tag + " is only allowed inside loops"); }
            return env;
        }
        self.unavailable("statement " + tag); return env;
    }
    def program(var self : Self, index : Int, env : Scope) : Scope {
        val statements = self.tree.nodes[index].children; var result = env;
        for (i in 0:statements.length()) {
            if (self.error == "") {
                if (DEBUG_TIMING) {
                    val before = debug.clock_ms();
                    result = self.stmt(statements[i], result);
                    val elapsed = debug.clock_ms() - before;
                    if (20 <= elapsed) {
                        val node = self.tree.nodes[statements[i]];
                        var label = node.tag;
                        if (node.text != "") { label = label + " " + node.text; }
                        debug.mark("typecheck stmt " + label + " +" + ("%d" % (elapsed,)) + "ms");
                    }
                } else {
                    result = self.stmt(statements[i], result);
                }
            }
        }
        return result;
    }
    def preflight(var self : Self, index : Int) : Unit {
        if (self.error != "") { return unit; }
        val node = self.tree.nodes[index]; val tag = node.tag;
        if (tag == "STypeAlias" or tag == "SRecordDef" or tag == "SVariantDef" or tag == "SEnumDef" or tag == "SImplementDef" or tag == "STraitDef" or tag == "STraitImplementDef" or tag == "SGenericDef") {
            var parameter_list = node.children[0];
            if (tag == "STraitImplementDef") { parameter_list = node.children[2]; }
            val params = self.tree.nodes[parameter_list].children;
            for (i in 0:params.length()) {
                val kind = self.tree.nodes[params[i]].tag;
                if (kind != "TypeParam" and kind != "IntParam" and kind != "IntPackParam") { self.unavailable("generic parameter " + kind); return unit; }
            }
        }
        for (i in 0:node.children.length()) { self.preflight(node.children[i]); }
    }
}

def template_storage(tree : parser.ParseResult) : Array[Scope] {
    var size = 0; if (tensor.program(tree.nodes)) { size = tree.nodes.length(); }
    return new Array[Scope](size, support.root());
}

def checking_tree(tree : parser.ParseResult) : parser.ParseResult {
    if (not tensor.program(tree.nodes)) { return tree; }
    val nodes = new Array[ast.Node](tree.nodes.length(), ast.Node("Error", "", new Array[Int](0)));
    for (i in 0:nodes.length()) { nodes[i] = tree.nodes[i]; }
    return parser.ParseResult(nodes, tree.root, tree.error, tree.line, tree.column);
}

export def check(tree : parser.ParseResult) : CheckResult {
    val watch = debug.stopwatch("typecheck");
    val types = ast.arena(); types.items[0] = ast.Node("Unknown", "", new Array[Int](0));
    types.leaf("Int", ""); types.leaf("Float", ""); types.leaf("Double", "");
    types.leaf("Bool", ""); types.leaf("String", ""); types.leaf("Unit", "");
    val placeholder = empty_function();
    val checker = Checker(checking_tree(tree), types, new Array[Int](tree.nodes.length(), -1), template_storage(tree), new Array[Function](8, placeholder), 0,
        support.table(), support.table(), ast.arena(), ast.arena(), support.table(), ast.arena(), support.table(), support.table(), "", false, false, 1, new Array[inference.Deferred](8,inference.empty()), 0, new Array[Int](8,-1));
    if (tree.error != "") { checker.error = "Cannot typecheck a failed parse result: " + tree.error; }
    val env = support.root();
    checker.preflight(tree.root);
    watch.mark("preflight");
    val result = checker.program(tree.root, env);
    watch.mark("program");
    checker.validate_methods(result);
    checker.finish_inference(result);
    watch.mark("validate_methods");
    watch.finish();
    val base = CheckerBase(types, result.vars, checker.functions, checker.function_count,
        checker.records, checker.variants, checker.constructors, checker.methods,
        checker.traits, checker.trait_impls, checker.generic_funcs, checker.method_ids);
    return CheckResult(checker.tree, types, result.vars, checker.expression_types, checker.error, checker.unsupported, base);
}

def library_globals(value : library.Library) : support.Bindings {
    val globals = support.bindings();
    for (i in 0:value.symbols.length()) {
        val symbol = value.symbols[i];
        if (0 <= symbol.type_id and (symbol.kind == "function" or symbol.kind == "value")) {
            var mutable = false;
            if (0 <= symbol.declaration_offset and symbol.declaration_offset < value.descriptors.length()) { mutable = (value.descriptors[symbol.declaration_offset].flags & 1) != 0; }
            globals.put(Binding(symbol.name, symbol.type_id, mutable, true, symbol.kind == "function"));
        }
    }
    return globals;
}

export def base_from_library(value : library.Library) : CheckerBase {
    val globals = library_globals(value);
    val unused = empty_function();
    return CheckerBase(value.types, globals, new Array[Function](0, unused), 0,
        support.table(), support.table(), ast.arena(), ast.arena(), support.table(), ast.arena(), support.table(), support.table());
}

export def base_from_library_with_metadata(value : library.Library, meta : metadata_ast.Metadata) : CheckerBase {
    val globals = library_globals(value);
    val unused=empty_function();
    # The metadata method arena stores [code_id, declaration] for codegen.
    # Register checker entries [declaration, implementation parameters] while
    # walking the signature declarations, without mutating the codegen arena.
    return CheckerBase(value.types, globals, new Array[Function](0,unused), 0,
        meta.records, meta.variants, ast.arena(), ast.arena(),
        support.table(), ast.arena(), support.table(), support.table());
}

export def check_with_base(tree : parser.ParseResult, base : CheckerBase) : CheckResult {
    val empty = empty_function();
    val functions = new Array[Function](base.function_count + 8, empty);
    for (i in 0:base.function_count) { functions[i] = base.functions[i]; }
    val method_ids = support.table();
    for (i in 0:base.method_ids.count) {
        if (not str.starts_with(base.method_ids.keys[i], "@tensor:") and not str.starts_with(base.method_ids.keys[i], "@infer:")) { method_ids.put(base.method_ids.keys[i], base.method_ids.values[i]); }
    }
    val checker = Checker(checking_tree(tree), base.types, new Array[Int](tree.nodes.length(), -1), template_storage(tree), functions,
        base.function_count, base.records.copy(), base.variants.copy(), base.constructors, base.methods,
        base.traits.copy(), base.trait_impls, base.generic_funcs.copy(), method_ids,
        "", false, false, base.methods.count, new Array[inference.Deferred](8,inference.empty()), 0, new Array[Int](8,-1));
    val env = Scope(base.globals.copy(), support.table(), support.table(), support.table(), -1, 0, 0);
    if (tree.error != "") { checker.error = "Cannot typecheck a failed parse result: " + tree.error; }
    debug.mark("check_with_base preflight");
    checker.preflight(tree.root);
    debug.mark("check_with_base program");
    val result = checker.program(tree.root, env);
    debug.mark("check_with_base validate");
    checker.validate_methods(result);
    checker.finish_inference(result);
    debug.mark("check_with_base done");
    return CheckResult(checker.tree, base.types, result.vars, checker.expression_types, checker.error, checker.unsupported, base);
}

def type_json(result : CheckResult, index : Int) : String {
    val typ = result.types.items[index];
    if (typ.tag == "ConstInt") { return "[\"ConstInt\"," + typ.text + "]"; }
    if (typ.tag == "Record" or typ.tag == "Variant" or typ.tag == "Trait" or typ.tag == "Enum" or typ.tag == "EnumCase") {
        var nominal = "[" + parser.quote(typ.tag) + ",[" + parser.quote(typ.text);
        for (i in 0:typ.children.length()) { nominal = nominal + "," + type_json(result, typ.children[i]); }
        return nominal + "]]";
    }
    var output = "[" + parser.quote(typ.tag) + ",[";
    for (i in 0:typ.children.length()) {
        if (i > 0) { output = output + ","; }
        output = output + type_json(result, typ.children[i]);
    }
    return output + "]]";
}
export def to_json(result : CheckResult) : String {
    if (result.error != "") {
        var kind = "type";
        if (result.unsupported) { kind = "unsupported"; }
        return "{\"kind\":" + parser.quote(kind) + ",\"error\":" + parser.quote(result.error) + "}";
    }
    var globals = "[";
    for (i in 0:result.globals.count) {
        val binding = result.globals.items[i];
        if (i > 0) { globals = globals + ","; }
        var mutable = 0; var initialized = 0;
        if (binding.mutable) { mutable = 1; }
        if (binding.initialized) { initialized = 1; }
        globals = globals + "[" + parser.quote(binding.name) + "," + type_json(result, binding.typ)
            + ",%d,%d]" % (mutable, initialized);
    }
    return "{\"version\":\"mulang-check-v1\",\"ast\":" + parser.to_json(result.tree)
        + ",\"globals\":" + globals + "]}";
}
