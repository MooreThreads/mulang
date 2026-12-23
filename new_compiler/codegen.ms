module new_compiler.codegen;

import new_compiler.bytecode as bc;
import new_compiler.codegen_cache as codegen_cache;
import new_parser.ast as ast;
import new_parser.tensor_support as tensor;
import new_parser.typechecker as checker;
import new_parser.type_support as support;
import new_parser.link_support as links;
import std.string as str;
import std.binary as binary;
import std.debug as debug;

record Env { names : support.IntTable, bindings : ast.Arena, arities : support.IntTable, sources : support.IntTable }
def environment() : Env { return Env(support.table(),ast.arena(),support.table(),support.table()); }
implement Env {
    def copy(self : Self) : Self { return Env(self.names.copy(),self.bindings,self.arities.copy(),self.sources.copy()); }
    def bind(self : Self, name : String, kind : String, slot : Int, typ : Int) : Unit {
        self.names.put(name,self.bindings.node(kind,name,[slot,typ]));
        self.arities.put(name,-1); self.sources.put(name,-1);
    }
}
record Function {
    image : bc.Image,
    code : ast.Arena,
    constants : ast.Nodes,
    captured : support.IntTable,
    var next_reg : Int,
    var next_label : Int,
    var max_args : Int,
    var break_label : Int,
    var continue_label : Int
}
def function(image : bc.Image, start : Int) : Function {
    return Function(image,ast.arena(),ast.nodes(),support.table(),start,0,0,-1,-1);
}
implement Function {
    def reg(var self : Self) : Int {
        val reg = self.next_reg; self.next_reg += 1;
        if (self.next_reg > 65535) { self.image.fail("VM register limit exceeded"); }
        return reg;
    }
    def label(var self : Self) : Int { val id = self.next_label; self.next_label += 1; return id; }
    def emit(self : Self, op : Int, args : Array[Int]) : Unit { self.code.node("%d" % (op,),"",args); }
    def mark(self : Self, label : Int) : Unit { self.emit(0,[label]); }
    def constant(self : Self, value : Int) : Int {
        for (i in 0:self.constants.count) { if (self.constants.items[i] == value) { return i; } }
        val id = self.constants.count;
        if (id > 65535) { self.image.fail("VM constant reference limit exceeded"); }
        self.constants.push(value); return id;
    }
    def load_int(var self : Self, value : Int) : Int {
        val reg = self.reg(); self.emit(1,[reg,self.constant(self.image.int_const(value))]); return reg;
    }
    def call(var self : Self, callee : Int, args : Array[Int]) : Int {
        if (args.length() > self.max_args) { self.max_args = args.length(); }
        val dst = self.reg(); val operands = new Array[Int](args.length()+2);
        operands[0] = dst; operands[1] = callee;
        for (i in 0:args.length()) { operands[i+2] = args[i]; }
        self.emit(13,operands); return dst;
    }
    def finish(var self : Self, id : Int, name : String, params : Int, captures : Int) : Unit {
        val result = self.reg(); self.emit(18,[result]); self.emit(14,[result]);
        var flags = 0; if (id == 0) { flags = 1; }
        self.image.add_code(bc.Code(id,name,flags,self.next_reg,params,captures,self.max_args,self.constants.array(),bc.instructions(self.code,self.image)));
    }
}

record Generator {
    checked : checker.CheckResult,
    image : bc.Image,
    globals : Env,
    records : support.IntTable,
    constructors : support.IntTable,
    variants : support.IntTable,
    aliases : support.IntTable,
    global_declarations : support.IntTable,
    constructor_globals : ast.Nodes,
    methods : ast.Arena,
    functions : ast.Arena,
    runtime_types : ast.Arena,
    var lambda_id : Int,
    stub_count : Int,
    precompiled : Bool
}
implement Generator {
    def fail(self : Self, error : String) : Unit { self.image.fail(error); }
    def collect_constructor_globals(var self : Self) : Unit {
        for (i in 0:self.constructors.count) {
            val name = self.constructors.keys[i];
            if (self.globals.names.get(name) >= 0) { self.constructor_globals.push(i); }
        }
    }
    def type_id(self : Self, tag : String, name : String, children : Array[Int]) : Int {
        for (i in 0:self.checked.types.count) {
            val node = self.checked.types.items[i]; var same = node.tag == tag and node.text == name and node.children.length() == children.length();
            if (same) { for (j in 0:children.length()) { if (node.children[j] != children[j]) { same = false; } } }
            if (same) { return i; }
        }
        return self.checked.types.node(tag,name,children);
    }
    def annotation(self : Self, index : Int, owner : Int) : Int {
        val node = self.checked.tree.nodes[index]; val tag = node.tag;
        if (tag == "TResolvedType") { return bc.integer(node.text); }
        if (tag == "TIntType") { return 1; }
        if (tag == "TFloatType") { return 2; }
        if (tag == "TDoubleType") { return 3; }
        if (tag == "TBoolType") { return 4; }
        if (tag == "TStringType") { return 5; }
        if (tag == "TUnitType") { return 6; }
        if (tag == "TNamedType" and node.text == "Self") { return owner; }
        if (tag == "TNamedType" or tag == "TAppliedType") {
            if (self.records.get(node.text) >= 0) { return self.type_id("Record",node.text,new Array[Int](0)); }
            if (self.variants.get(node.text) >= 0) {
                val definition = self.checked.tree.nodes[self.variants.get(node.text)];
                var kind = "Variant"; if (definition.tag == "SEnumDef") { kind = "Enum"; }
                return self.type_id(kind,node.text,new Array[Int](0));
            }
            val alias = self.aliases.get(node.text);
            if (alias >= 0) {
                val definition = self.checked.tree.nodes[alias];
                if (self.checked.tree.nodes[definition.children[0]].children.length() == 0) { return self.annotation(definition.children[1],owner); }
            }
            for (i in 1:self.checked.types.count) {
                val candidate = self.checked.types.items[i];
                if ((candidate.tag == "Trait" or candidate.tag == "EnumCase") and candidate.text == node.text) { return i; }
            }
            val declarations = self.checked.tree.nodes[self.checked.tree.root].children;
            for (i in 0:declarations.length()) { val declaration = self.checked.tree.nodes[declarations[i]]; if (declaration.tag == "STraitDef" and declaration.text == node.text) { return self.type_id("Trait",node.text,new Array[Int](0)); } }
            return 0;
        }
        if (tag == "TUnionType") {
            val values = ast.nodes();
            for (i in 0:node.children.length()) {
                val typ = self.annotation(node.children[i], owner); val member = self.checked.types.items[typ];
                if (member.tag == "Union") { for (j in 0:member.children.length()) { values.push(member.children[j]); } }
                else { values.push(typ); }
            }
            val entries = values.array();
            for (i in 1:entries.length()) { val value = entries[i]; var j = i; while (j > 0 and entries[j-1] > value) { entries[j] = entries[j-1]; j = j - 1; } entries[j] = value; }
            val members = ast.nodes();
            for (i in 0:entries.length()) { if (i == 0 or entries[i] != entries[i-1]) { members.push(entries[i]); } }
            if (members.count == 1) { return members.items[0]; }
            return self.type_id("Union", "", members.array());
        }
        if (tag == "TArrayType") { return self.type_id("Array","",[self.annotation(node.children[0],owner)]); }
        if (tag == "TFuncType") {
            return self.type_id("Func","",[self.annotation(node.children[0],owner),self.annotation(node.children[1],owner)]);
        }
        if (tag == "TTupleType") {
            val children = self.checked.tree.nodes[node.children[0]].children; val args = new Array[Int](children.length());
            for (i in 0:args.length()) { args[i] = self.annotation(children[i],owner); }
            return self.type_id("Tuple","",args);
        }
        return 0;
    }
    def signature(self : Self, method : Int, owner : Int) : Int {
        val node = self.checked.tree.nodes[method]; val params = self.checked.tree.nodes[node.children[0]].children; val types = new Array[Int](params.length());
        for (i in 1:params.length()) { types[i-1] = self.annotation(self.checked.tree.nodes[params[i]].children[1],owner); }
        var result = 6; val annotation = self.checked.tree.nodes[node.children[1]];
        if (annotation.tag == "Some") { result = self.annotation(annotation.children[0],owner); }
        types[types.length()-1] = result; return self.type_id("Func","",types);
    }
    def typ(self : Self, index : Int, env : Env) : Int {
        val resolved = self.checked.expression_types[index]; if (resolved > 0) { return resolved; }
        val node = self.checked.tree.nodes[index]; val c = node.children;
        if (node.tag == "EVar") {
            val id = env.names.get(node.text);
            if (id >= 0) { return env.bindings.items[id].children[1]; }
        }
        if (node.tag == "EInt") { return 1; }
        if (node.tag == "EFloat") { return 2; }
        if (node.tag == "EDouble") { return 3; }
        if (node.tag == "EBool") { return 4; }
        if (node.tag == "EString") { return 5; }
        if (node.tag == "EUnit") { return 6; }
        if (node.tag == "EConditional") { return self.typ(c[1],env); }
        if (node.tag == "ENewArray") { return self.type_id("Array","",[self.annotation(c[0],0)]); }
        if (node.tag == "EUnaryOp" or node.tag == "EBinOp") { return self.typ(c[0],env); }
        if (node.tag == "ESubscript") {
            val base = self.checked.types.items[self.typ(c[0],env)];
            if (base.tag == "Array") { return base.children[0]; }
        }
        if (node.tag == "ECall") {
            val callee = self.checked.tree.nodes[c[0]]; var name = callee.text;
            if (callee.tag == "ESubscript") { name = self.checked.tree.nodes[callee.children[0]].text; }
            if (self.records.get(name) >= 0) { return self.type_id("Record",name,new Array[Int](0)); }
            val ctor = self.constructors.get(name);
            if (ctor >= 0) { return self.type_id("Variant",self.runtime_types.items[ctor+1].tag,new Array[Int](0)); }
            val function_type = self.checked.types.items[self.typ(c[0],env)];
            if (function_type.tag == "Func" and function_type.children.length() > 0) { return function_type.children[function_type.children.length()-1]; }
        }
        if (node.tag == "EFieldAccess") {
            val owner_id = self.typ(c[0],env); val owner = self.checked.types.items[owner_id];
            val fields = self.fields(owner.text);
            for (i in 0:fields.length()) {
                val field = self.checked.tree.nodes[fields[i]];
                if (field.text == node.text) { return self.annotation(field.children[1],0); }
            }
            for (i in 1:self.methods.count) {
                val method = self.methods.items[i]; if (method.tag == owner.text and method.text == node.text) { return self.signature(method.children[1],owner_id); }
            }
            if (owner.tag == "Trait") {
                val declarations = self.checked.tree.nodes[self.checked.tree.root].children;
                for (i in 0:declarations.length()) {
                    val declaration = self.checked.tree.nodes[declarations[i]];
                    if (declaration.tag == "STraitDef" and declaration.text == owner.text) {
                        val methods = self.checked.tree.nodes[declaration.children[1]].children;
                        for (j in 0:methods.length()) { if (self.checked.tree.nodes[methods[j]].text == node.text) { return self.signature(methods[j],owner_id); } }
                    }
                }
            }
        }
        return 0;
    }
    def fields(self : Self, name : String) : Array[Int] {
        val id = self.records.get(name);
        if (id >= 0) { return self.checked.tree.nodes[self.checked.tree.nodes[id].children[1]].children; }
        return new Array[Int](0);
    }
    def declare_type(self : Self, name : String, nominal : String, fields : Array[Int], kind : Int) : Int {
        val ids = new Array[Int](fields.length());
        for (i in 0:fields.length()) { ids[i] = self.image.string(self.checked.tree.nodes[fields[i]].text); }
        val field_list = self.image.lists.node("","",ids); val methods = self.image.lists.node("","",new Array[Int](0));
        val id = self.image.types.node("",name,[kind,field_list,methods])-1;
        self.runtime_types.node(nominal,name,fields); self.constructors.put(name,id); return id;
    }
    def checked_global(self : Self, name : String) : Int {
        val id = self.checked.globals.find(name); if (id < 0) { return 0; }
        return self.checked.globals.items[id].typ;
    }
    # Global slots are allocated ahead of emission, but a later declaration
    # must not shadow an earlier constructor reference. Named function bodies
    # see declarations through their own definition; deferred methods see all.
    def globals_at(self : Self, declaration : Int) : Env {
        val env = self.globals.copy();
        for (i in 0:self.constructor_globals.count) {
            val name = self.constructors.keys[self.constructor_globals.items[i]];
            val where = self.global_declarations.get(name);
            if (where < 0 or declaration < where) {
                env.names.put(name,-1); env.arities.put(name,-1); env.sources.put(name,-1);
            }
        }
        return env;
    }
    def bind_global(self : Self, env : Env, name : String) : Unit {
        env.names.put(name,self.globals.names.get(name));
        env.arities.put(name,self.globals.arities.get(name));
        env.sources.put(name,self.globals.sources.get(name));
    }
    def declare_function(self : Self, name : String, params : Int, body : Int, owner : String) : Unit {
        val code = self.image.code_id();
        val slot = self.image.global(name,false,2,code); self.globals.bind(name,"global",slot,self.checked_global(name));
        self.functions.node(owner,name,[code,params,body]);
        var arity = self.checked.tree.nodes[params].children.length(); if (owner != "") { arity = arity-1; }
        self.globals.arities.put(name,arity);
    }
    def extern_tag(self : Self, index : Int, parameter : Bool, mutable : Bool) : Int {
        val typ = self.annotation(index,0);
        if (typ == 6) { return 1; }
        if (typ == 4) { return 2; }
        if (typ == 1) { return 3; }
        if (typ == 3) { return 4; }
        if (typ == 5) { return 5; }
        if (parameter and self.checked.types.items[typ].tag == "Tensor") { if (mutable) { return 7; } return 6; }
        self.fail("VM extern supports scalar results and scalar or Tensor arguments"); return 1;
    }
    def declare_extern(self : Self, index : Int) : Unit {
        val node = self.checked.tree.nodes[index]; val params = self.checked.tree.nodes[node.children[0]].children;
        var binding = node.text;
        if (node.children.length() > 2) { binding = self.checked.tree.nodes[node.children[2]].text; }
        val ad_mode = tensor.autodiff(binding);
        if (ad_mode >= 0) {
            val code = self.image.code_id(); val slot = self.image.global(node.text,false,2,code);
            self.globals.bind(node.text,"global",slot,self.checked_global(node.text));
            self.globals.arities.put(node.text,params.length());
            self.functions.node("@autodiff:%d"%(ad_mode,),node.text,[code,node.children[0],-1]); return unit;
        }
        val tags = new Array[Int](params.length()+1); tags[0] = self.extern_tag(node.children[1],false,false);
        for (i in 0:params.length()) {
            val param = self.checked.tree.nodes[params[i]];
            tags[i+1] = self.extern_tag(param.children[1],true,self.checked.tree.nodes[param.children[0]].tag == "Mutable");
        }
        var module_name = "<main>"; var symbol = binding;
        if (str.starts_with(binding,"__mod_")) {
            val payload = str.substring(binding,6,str.length(binding)-6); var start = 0; var found = str.index_of_from(payload,"__",0);
            while (found >= 0) {
                if (start == 0) { module_name = ""; } else { module_name = module_name + "."; }
                module_name = module_name+str.substring(payload,start,found-start); start = found+2; found = str.index_of_from(payload,"__",start);
            }
            symbol = str.substring(payload,start,str.length(payload)-start);
        }
        val external = self.image.externs.node(symbol,module_name,tags)-1;
        val slot = self.image.global(node.text,false,3,external); self.globals.bind(node.text,"global",slot,self.checked_global(node.text));
    }
    def declarations(self : Self) : Unit {
        val body = self.checked.tree.nodes[self.checked.tree.root].children;
        var start = 0;
        if (self.stub_count > 0) { start = self.stub_count; }
        for (i in start:body.length()) {
            val node = self.checked.tree.nodes[body[i]];
            if (debug.enabled()) { debug.mark("decl pass1 " + node.tag + " " + node.text); }
            if (node.tag == "STypeAlias") { self.aliases.put(node.text,body[i]); }
            if (node.tag == "SRecordDef") {
                self.records.put(node.text,body[i]); self.declare_type(node.text,node.text,self.fields(node.text),1);
            }
            if (node.tag == "SVariantDef" or node.tag == "SEnumDef") {
                self.variants.put(node.text,body[i]); val constructors = self.checked.tree.nodes[node.children[1]].children;
                for (j in 0:constructors.length()) {
                    val ctor = self.checked.tree.nodes[constructors[j]];
                    self.declare_type(ctor.text,node.text,self.checked.tree.nodes[ctor.children[0]].children,2);
                }
            }
        }
        var start = 0;
        if (self.stub_count > 0) { start = self.stub_count; }
        for (i in start:body.length()) {
            val node = self.checked.tree.nodes[body[i]];
            if (debug.enabled()) { debug.mark("decl pass2 " + node.tag + " " + node.text); }
            if (node.tag == "SImplementDef" or node.tag == "STraitImplementDef") {
                var owner = node.text; var method_list = node.children[1];
                if (node.tag == "STraitImplementDef") { owner = self.checked.tree.nodes[node.children[1]].text; method_list = node.children[3]; }
                val methods = self.checked.tree.nodes[method_list].children;
                for (j in 0:methods.length()) {
                    val method = self.checked.tree.nodes[methods[j]]; val code = self.image.next_code;
                    val name = "__vm_method_"+owner+"__"+method.text+"__%d" % (code,);
                    self.declare_function(name,method.children[0],method.children[2],owner);
                    self.methods.node(owner,method.text,[code,methods[j]]);
                }
            }
        }
        for (i in 1:self.runtime_types.count) {
            val typ = self.runtime_types.items[i]; val methods = ast.nodes();
            for (j in 1:self.methods.count) {
                val method = self.methods.items[j];
                if (method.tag == typ.tag) { methods.push(self.image.string(method.text)); methods.push(0); methods.push(method.children[0]); }
            }
            val target = self.image.types.items[i];
            self.image.types.items[i] = ast.Node(target.tag,target.text,[target.children[0],target.children[1],self.image.lists.node("","",methods.array())]);
        }
        var start = 0;
        if (self.stub_count > 0) { start = self.stub_count; }
        for (i in start:body.length()) {
            val node = self.checked.tree.nodes[body[i]];
            if (debug.enabled()) { debug.mark("decl pass3 " + node.tag + " " + node.text); }
            if (node.tag == "SDef") {
                self.declare_function(node.text,node.children[0],node.children[2],"");
                self.globals.sources.put(node.text,body[i]); self.global_declarations.put(node.text,body[i]);
            }
            if (node.tag == "SGenericDef" and not tensor.template(self.checked.tree.nodes, body[i])) {
                self.declare_function(node.text,node.children[1],node.children[3],"");
                self.globals.sources.put(node.text,body[i]); self.global_declarations.put(node.text,body[i]);
            }
            if (node.tag == "SExternDef") { self.declare_extern(body[i]); self.global_declarations.put(node.text,body[i]); }
        }
        var start = 0;
        if (self.stub_count > 0) { start = self.stub_count; }
        for (i in start:body.length()) {
            val node = self.checked.tree.nodes[body[i]];
            if (node.tag == "SVar") {
                val slot = self.image.global(node.text,self.checked.tree.nodes[node.children[0]].tag == "Mutable",0,0);
                self.globals.bind(node.text,"global",slot,self.checked_global(node.text));
                self.global_declarations.put(node.text,body[i]);
            }
        }
    }
    def load(self : Self, fn : Function, env : Env, name : String) : Int {
        val id = env.names.get(name);
        if (id < 0) { self.fail("Unknown VM binding: "+name); return 0; }
        val binding = env.bindings.items[id];
        if (binding.tag == "local") { return binding.children[0]; }
        val reg = fn.reg(); var op = 2; if (binding.tag == "cell") { op = 20; }
        fn.emit(op,[reg,binding.children[0]]); return reg;
    }
    def store(self : Self, fn : Function, env : Env, name : String, reg : Int) : Unit {
        val id = env.names.get(name);
        if (id < 0) { self.fail("Unknown VM assignment: "+name); return unit; }
        val binding = env.bindings.items[id]; var op = 4;
        if (binding.tag == "global") { op = 3; } if (binding.tag == "cell") { op = 21; }
        fn.emit(op,[binding.children[0],reg]);
    }
    def method(self : Self, fn : Function, receiver : Int, name : String) : Int {
        val reg = fn.reg(); fn.emit(50,[reg,receiver,self.image.string(name),0]); return reg;
    }
    def array_iterator(self : Self) : Unit {
        val name = "__builtin_ArrayIter";
        if (self.constructors.get(name) >= 0) { return unit; }
        val fields = self.image.lists.node("","",[self.image.string("array"),self.image.string("index")]);
        val methods = self.image.lists.node("","",new Array[Int](0));
        val id = self.image.types.node("",name,[1,fields,methods])-1;
        self.runtime_types.node(name,name,new Array[Int](0)); self.constructors.put(name,id);
    }
    def constructor_value(self : Self, fn : Function, name : String) : Int {
        val id = self.constructors.get(name);
        if (id < 0) { self.fail("Unknown VM constructor value: "+name); return 0; }
        val fields = self.runtime_types.items[id+1].children; val code = self.image.code_id(); val inner = function(self.image,fields.length());
        val operands = new Array[Int](fields.length()+2); operands[0] = inner.reg(); operands[1] = id;
        for (i in 0:fields.length()) { operands[i+2] = i; }
        inner.emit(23,operands); inner.emit(14,[operands[0]]); inner.finish(code,"<constructor:"+name+">",fields.length(),0);
        val reg = fn.reg(); fn.emit(22,[reg,code]); return reg;
    }
    def source(self : Self, index : Int, env : Env, depth : Int) : Int {
        if (depth > 16) { return -1; }
        val node = self.checked.tree.nodes[index];
        if (node.tag == "EVar") { return env.sources.get(node.text); }
        if (node.tag == "ELambda") { return index; }
        if (node.tag == "ESubscript") {
            if (self.checked.types.items[self.typ(node.children[0],env)].tag == "Array") { return -1; }
            return self.source(node.children[0],env,depth+1);
        }
        # Returned function values have runtime provenance: parameters, local
        # bindings and control flow can select different physical arities.
        return -1;
    }
    def type_arity(self : Self, typ : Int) : Int {
        val node = self.checked.types.items[typ];
        if (node.tag != "Func") { return -1; }
        if (node.children.length() == 1) { return 0; }
        var count = node.children.length()-1;
        if (node.children.length() > 0) { val tail = self.type_arity(node.children[node.children.length()-1]); if (tail > 0) { count += tail; } }
        return count;
    }
    def arity(self : Self, index : Int, env : Env) : Int {
        val node = self.checked.tree.nodes[index];
        val source = self.source(index,env,0);
        if (source >= 0) {
            val definition = self.checked.tree.nodes[source];
            if (definition.tag == "ELambda") { return 1; }
            var params = definition.children[0]; if (definition.tag == "SGenericDef") { params = definition.children[1]; }
            return self.checked.tree.nodes[params].children.length();
        }
        if (node.tag == "ELambda") { return 1; }
        if (node.tag == "ESubscript") {
            if (self.checked.types.items[self.typ(node.children[0],env)].tag == "Array") { return self.type_arity(self.typ(index,env)); }
            return self.arity(node.children[0],env);
        }
        if (node.tag == "EVar") {
            val bound = env.arities.get(node.text); if (bound >= 0) { return bound; }
            val constructor = self.constructors.get(node.text);
            if (constructor >= 0 and env.names.get(node.text) < 0) { return self.runtime_types.items[constructor+1].children.length(); }
        }
        if (node.tag == "EFieldAccess") {
            val owner = self.checked.types.items[self.typ(node.children[0],env)];
            if (owner.tag == "Array" or owner.tag == "Iterator") { return 0; }
            if (owner.tag == "Trait") { val method = self.checked.types.items[self.typ(index,env)]; if (method.tag == "Func") { return method.children.length()-1; } }
            for (i in 1:self.methods.count) {
                val method = self.methods.items[i];
                if (method.tag == owner.text and method.text == node.text) {
                    for (j in 1:self.functions.count) {
                        val function = self.functions.items[j];
                        if (function.children[0] == method.children[0]) { return self.checked.tree.nodes[function.children[1]].children.length()-1; }
                    }
                }
            }
        }
        return self.type_arity(self.typ(index,env));
    }
    def apply(self : Self, fn : Function, target : Int, args : Array[Int], arity : Int, bound : Int) : Int {
        if (arity < 0 or arity == args.length()) { return fn.call(target,args); }
        if (arity > args.length()) {
            val code = self.image.code_id(); val remaining = arity-args.length(); val inner = function(self.image,remaining+args.length()+1);
            val callee = inner.reg(); inner.emit(20,[callee,remaining]); val all = new Array[Int](arity);
            for (i in 0:args.length()) { all[i] = inner.reg(); inner.emit(20,[all[i],remaining+1+i]); }
            for (i in 0:remaining) { all[args.length()+i] = i; }
            inner.emit(14,[inner.call(callee,all)]); inner.finish(code,"<partial_%d>" % (code,),remaining,args.length()+1);
            val captures = new Array[Int](args.length()+3); captures[0] = fn.reg(); captures[1] = code; captures[2] = fn.reg();
            fn.emit(19,[captures[2]]); fn.emit(21,[captures[2],target]);
            for (i in 0:args.length()) { val cell = fn.reg(); fn.emit(19,[cell]); fn.emit(21,[cell,args[i]]); captures[i+3] = cell; }
            fn.emit(22,captures); return captures[0];
        }
        val first = new Array[Int](arity); val rest = new Array[Int](args.length()-arity);
        for (i in 0:first.length()) { first[i] = args[i]; }
        for (i in 0:rest.length()) { rest[i] = args[arity+i]; }
        return self.dynamic_apply(fn,fn.call(target,first),rest,bound-arity);
    }
    def proven_arity(self : Self, index : Int, env : Env) : Bool {
        if (debug.enabled()) { debug.mark("proven start " + self.checked.tree.nodes[index].text); }
        if (self.source(index,env,0) >= 0) { return true; }
        val node = self.checked.tree.nodes[index];
        if (node.tag == "ESubscript") {
            if (self.checked.types.items[self.typ(node.children[0],env)].tag == "Array") { return false; }
            return self.proven_arity(node.children[0],env);
        }
        if (node.tag == "EVar") {
            val id = env.names.get(node.text);
            if (debug.enabled()) { debug.mark("proven var " + node.text + " id " + ("%d" % (id,))); }
            if (id >= 0) {
                val binding = env.bindings.items[id];
                if (debug.enabled()) { debug.mark("proven binding " + binding.tag + " slot " + ("%d" % (binding.children[0],)) + " globals " + ("%d" % (self.image.globals.count,))); }
                if (binding.tag == "global" and self.image.globals.items[binding.children[0]+1].children[1] == 3) { return true; }
            }
            if (self.constructors.get(node.text) >= 0 and id < 0) { return true; }
        }
        if (node.tag == "EFieldAccess") {
            val owner = self.checked.types.items[self.typ(node.children[0],env)];
            if (owner.tag == "Array" or owner.tag == "Iterator" or owner.tag == "Variant" or owner.tag == "Trait") { return true; }
            if (owner.tag == "Record") {
                val fields = self.fields(owner.text);
                for (i in 0:fields.length()) { if (self.checked.tree.nodes[fields[i]].text == node.text) { return false; } }
                return true;
            }
        }
        return false;
    }
    # Arguments here are already saved values (pipe/composition and one call
    # stage). Nonempty application never inserts an implicit empty call.
    def dynamic_apply(self : Self, fn : Function, target : Int, args : Array[Int], bound : Int) : Int {
        if (args.length() == 0) { return fn.call(target,args); }
        var current = target;
        for (position in 0:args.length()) {
            val maximum = bound-position;
            if (maximum <= 1) { current = fn.call(current,[args[position]]); }
            else {
                val saved = fn.reg(); fn.emit(4,[saved,current]);
                val result = fn.reg(); val end = fn.label();
                val arity = fn.call(self.method(fn,saved,"__arity__"),new Array[Int](0)); val condition = fn.reg();
                for (count in 1:maximum+1) {
                    val next = fn.label(); val expected = fn.load_int(count);
                    fn.emit(9,[5,condition,arity,expected]); fn.emit(12,[condition,next]);
                    val value = self.apply(fn,saved,[args[position]],count,count);
                    fn.emit(4,[result,value]); fn.emit(11,[end]); fn.mark(next);
                }
                # Invalid runtime signatures still fail through exact-arity CALL.
                val value = fn.call(saved,[args[position]]); fn.emit(4,[result,value]);
                fn.mark(end); current = result;
            }
        }
        return current;
    }
    def call_expression(self : Self, fn : Function, env : Env, callee : Int, args : Array[Int]) : Int {
        if (debug.enabled()) { debug.mark("call start " + self.checked.tree.nodes[callee].text); }
        val target = fn.reg(); fn.emit(4,[target,self.expression(fn,env,callee)]);
        if (debug.enabled()) { debug.mark("call callee done"); }
        if (args.length() == 0) { return fn.call(target,new Array[Int](0)); }
        val bound = self.type_arity(self.typ(callee,env));
        if (debug.enabled()) { debug.mark("call typ done bound " + ("%d" % (bound,))); }
        var current = target; var position = 0;
        # A known declaration only captures inputs until its physical parameter
        # group is complete. It is safe to combine that prefix into one CALL.
        if (self.proven_arity(callee,env)) {
            val arity = self.arity(callee,env); var count = arity;
            if (count > args.length()) { count = args.length(); }
            if (count > 0) {
                val values = new Array[Int](count);
                for (i in 0:count) { values[i] = self.expression(fn,env,self.checked.tree.nodes[args[i]].children[0]); }
                current = self.apply(fn,current,values,arity,bound); position = count;
            }
        }
        for (i in position:args.length()) {
            val value = self.expression(fn,env,self.checked.tree.nodes[args[i]].children[0]);
            current = self.dynamic_apply(fn,current,[value],bound-i);
        }
        return current;
    }
    def overload(self : Self, typ : Int, name : String) : Bool {
        val owner = self.checked.types.items[typ];
        if (owner.tag == "Tensor" and name == "__add__") { return true; }
        if (owner.tag != "Record" and owner.tag != "Variant" and owner.tag != "Trait") { return false; }
        if (owner.tag == "Trait") { return true; }
        for (i in 1:self.methods.count) { val method = self.methods.items[i]; if (method.tag == owner.text and method.text == name) { return true; } }
        return false;
    }
    def compose(self : Self, fn : Function, left : Int, right : Int, left_bound : Int, right_bound : Int) : Int {
        val code = self.image.code_id(); val inner = function(self.image,3); val first = inner.reg(); val second = inner.reg();
        inner.emit(20,[first,1]); inner.emit(20,[second,2]);
        val value = self.dynamic_apply(inner,first,[0],left_bound);
        inner.emit(14,[self.dynamic_apply(inner,second,[value],right_bound)]); inner.finish(code,"<compose_%d>" % (code,),1,2);
        val a = fn.reg(); val b = fn.reg(); fn.emit(19,[a]); fn.emit(21,[a,left]); fn.emit(19,[b]); fn.emit(21,[b,right]);
        val reg = fn.reg(); fn.emit(22,[reg,code,a,b]); return reg;
    }
    def captures(self : Self, fn : Function, index : Int, nested : Bool) : Unit {
        val node = self.checked.tree.nodes[index]; var active = nested;
        if (node.tag == "SDef" or node.tag == "ELambda") { active = true; }
        # Over-approximation is safe: shadowed references may box an extra local,
        # while every actual capture and captured assignment is included.
        if (active and (node.tag == "EVar" or node.tag == "SAssign")) { fn.captured.put(node.text,1); }
        for (i in 0:node.children.length()) { self.captures(fn,node.children[i],active); }
    }
    def closure(var self : Self, fn : Function, env : Env, parameters : Array[Int], body : Int, expression : Bool, name : String) : Int {
        val code = self.image.code_id(); val captures = ast.nodes();
        for (i in 0:env.names.count) {
            val id = env.names.values[i]; if (id >= 0) { if (env.bindings.items[id].tag == "cell") { captures.push(id); } }
        }
        val inner = function(self.image,parameters.length()+captures.count); val scope = env.copy();
        self.captures(inner,body,false);
        for (i in 0:captures.count) {
            val binding = env.bindings.items[captures.items[i]];
            scope.bind(binding.text,"cell",parameters.length()+i,binding.children[1]);
            val arity = env.arities.get(binding.text); if (arity >= 0) { scope.arities.put(binding.text,arity); }
            val source = env.sources.get(binding.text); if (source >= 0) { scope.sources.put(binding.text,source); }
        }
        for (i in 0:parameters.length()) {
            val param = self.checked.tree.nodes[parameters[i]]; var annotation = param.children[1]; var typ = 0;
            if (param.tag == "LambdaParam") {
                val optional = self.checked.tree.nodes[annotation];
                if (optional.tag == "Some") { annotation = optional.children[0]; typ = self.annotation(annotation,0); }
            } else { typ = self.annotation(annotation,0); }
            if (inner.captured.get(param.text) >= 0) {
                val cell = inner.reg(); inner.emit(19,[cell]); inner.emit(21,[cell,i]); scope.bind(param.text,"cell",cell,typ);
            } else { scope.bind(param.text,"local",i,typ); }
        }
        if (expression) { inner.emit(14,[self.expression(inner,scope,body)]); }
        else { self.block(inner,scope,body,false); }
        inner.finish(code,name,parameters.length(),captures.count);
        val operands = new Array[Int](captures.count+2); operands[0] = fn.reg(); operands[1] = code;
        for (i in 0:captures.count) { operands[i+2] = env.bindings.items[captures.items[i]].children[0]; }
        fn.emit(22,operands); return operands[0];
    }
    def expression(var self : Self, fn : Function, env : Env, index : Int) : Int {
        if (self.image.error != "") { return 0; }
        val node = self.checked.tree.nodes[index]; val tag = node.tag; val c = node.children;
        if (tag == "EConditional") {
            val condition = self.expression(fn,env,c[0]); val otherwise = fn.label(); val end = fn.label(); val result = fn.reg();
            fn.emit(12,[condition,otherwise]);
            val selected = self.expression(fn,env,c[1]); fn.emit(4,[result,selected]); fn.emit(11,[end]);
            fn.mark(otherwise); val alternative = self.expression(fn,env,c[2]); fn.emit(4,[result,alternative]); fn.mark(end);
            return result;
        }
        if (tag == "EInt") { return fn.load_int(bc.integer(node.text)); }
        if (tag == "EFloat" or tag == "EDouble") {
            var payload = binary.float64_le(binary.float_literal(node.text)); var kind = 7;
            if (tag == "EFloat") { payload = binary.float32_le(binary.float_literal(node.text)); kind = 6; }
            val reg = fn.reg(); fn.emit(1,[reg,fn.constant(self.image.constant(kind,payload))]); return reg;
        }
        if (tag == "EString") { val reg = fn.reg(); fn.emit(1,[reg,fn.constant(self.image.string_const(node.text))]); return reg; }
        if (tag == "EBool" or tag == "EUnit") {
            val reg = fn.reg(); var op = 18;
            if (tag == "EBool") { op = 17; if (node.text == "true") { op = 16; } }
            fn.emit(op,[reg]); return reg;
        }
        if (tag == "EVar") {
            if (env.names.get(node.text) < 0 and self.constructors.get(node.text) >= 0) { return self.constructor_value(fn,node.text); }
            return self.load(fn,env,node.text);
        }
        if (tag == "ELambda") {
            val name = "<lambda_%d>" % (self.lambda_id,); self.lambda_id += 1;
            return self.closure(fn,env,[c[0]],c[1],true,name);
        }
        if (tag == "EUnaryOp") {
            if (node.text == "BitNot" and self.overload(self.typ(c[0],env),"__invert__")) {
                return fn.call(self.method(fn,self.expression(fn,env,c[0]),"__invert__"),new Array[Int](0));
            }
            val value = self.expression(fn,env,c[0]); val reg = fn.reg();
            if (node.text == "BitNot") { fn.emit(56,[reg,value]); return reg; }
            if (node.text == "Not") { val zero = fn.reg(); fn.emit(17,[zero]); fn.emit(9,[5,reg,value,zero]); return reg; }
            val zero = fn.reg(); val typ = self.typ(c[0],env); var op = 6; var constant = self.image.int_const(0);
            if (typ == 2) { op = 31; constant = self.image.constant(6,binary.float32_le(0.0)); }
            if (typ == 3) { op = 36; constant = self.image.constant(7,binary.float64_le(0.0)); }
            fn.emit(1,[zero,fn.constant(constant)]); fn.emit(op,[reg,zero,value]); return reg;
        }
        if (tag == "ETupleLiteral" or tag == "EArrayLiteral") {
            val items = self.checked.tree.nodes[c[0]].children; val regs = new Array[Int](items.length()+1);
            for (i in 0:items.length()) { regs[i+1] = self.expression(fn,env,items[i]); }
            regs[0] = fn.reg(); var op = 28; if (tag == "ETupleLiteral") { op = 45; }
            fn.emit(op,regs); return regs[0];
        }
        if (tag == "ETensorIntrinsic") {
            val typ = self.checked.types.items[self.annotation(c[0],0)];
            val mode = bc.integer(node.text); val inputs = self.checked.tree.nodes[c[1]].children;
            val registers = new Array[Int](inputs.length());
            for (i in 0:inputs.length()) { registers[i] = self.expression(fn,env,inputs[i]); }
            val dimensions = new Array[Int](typ.children.length()); val shape = fn.reg(); dimensions[0] = shape;
            var dynamic = false;
            for (i in 1:typ.children.length()) {
                val dim = self.checked.types.items[typ.children[i]]; var value = -1;
                if (dim.tag == "ConstInt") { value = bc.integer(dim.text); } else { dynamic = true; }
                dimensions[i] = fn.load_int(value);
            }
            fn.emit(28,dimensions);
            var actual = shape; if (dynamic or mode == 9) { actual = registers[registers.length()-1]; }
            val dtype = self.checked.types.items[typ.children[0]];
            val tag_reg = fn.reg(); fn.emit(23,[tag_reg,self.constructors.get(dtype.text)]);
            var input = fn.reg(); fn.emit(18,[input]);
            if (mode >= 2 and mode != 9) { input = registers[0]; }
            var storage_mode=mode; if(mode==9) { storage_mode=0; }
            val result = fn.reg(); fn.emit(62,[result,tag_reg,actual,shape,input,storage_mode]);
            if (self.image.minor < 1) { self.image.minor = 1; }
            return result;
        }
        if (tag == "ENewArray") {
            val size = self.expression(fn,env,c[1]); val reg = fn.reg(); val initial = self.checked.tree.nodes[c[2]];
            if (initial.tag == "None") {
                val typ = self.annotation(c[0],0); var kind = 0;
                if (typ == 1) { kind = 1; } if (typ == 4) { kind = 2; } if (typ == 5) { kind = 3; }
                if (typ == 6) { kind = 4; } if (typ == 2) { kind = 6; } if (typ == 3) { kind = 7; }
                if (self.checked.types.items[typ].tag == "Array") { kind = 5; }
                if (kind == 0) { self.fail("VM array element has no default value"); return 0; }
                fn.emit(25,[reg,size,kind]); return reg;
            }
            fn.emit(25,[reg,size,4]); val counter = fn.load_int(0); val one = fn.load_int(1); val condition = fn.reg(); val start = fn.label(); val end = fn.label();
            fn.mark(start); fn.emit(9,[1,condition,counter,size]); fn.emit(12,[condition,end]);
            val value = self.expression(fn,env,initial.children[0]); fn.emit(27,[reg,counter,value]);
            fn.emit(5,[counter,counter,one]); fn.emit(11,[start]); fn.mark(end); return reg;
        }
        if (tag == "ECall") {
            val callee = self.checked.tree.nodes[c[0]]; val args = self.checked.tree.nodes[c[1]].children;
            var name = callee.text;
            if (callee.tag == "ESubscript") { name = self.checked.tree.nodes[callee.children[0]].text; }
            val ctor = self.constructors.get(name);
            if ((callee.tag == "EVar" or callee.tag == "ESubscript") and ctor >= 0 and env.names.get(name) < 0) {
                # Image field names survive binary-library loading; the source
                # AST indices in runtime_types belong to the original library.
                val fields = self.image.lists.items[self.image.types.items[ctor+1].children[1]].children;
                val values = new Array[Int](fields.length()+2); values[1] = ctor;
                val evaluated = new Array[Int](args.length());
                for (j in 0:args.length()) { evaluated[j] = self.expression(fn,env,self.checked.tree.nodes[args[j]].children[0]); }
                for (i in 0:fields.length()) {
                    var argument = -1;
                    for (j in 0:args.length()) {
                        val arg = self.checked.tree.nodes[args[j]];
                        if ((arg.tag == "PositionalArg" and i == j) or (arg.tag == "NamedArg" and arg.text == self.image.strings.keys[fields[i]])) { argument = j; }
                    }
                    if (argument < 0) { self.fail("Missing constructor field"); return 0; }
                    values[i+2] = evaluated[argument];
                }
                values[0] = fn.reg(); fn.emit(23,values); return values[0];
            }
            if (callee.tag == "EVar" and (name == "cvtInt" or name == "cvtFloat" or name == "cvtDouble")) {
                val src = self.expression(fn,env,self.checked.tree.nodes[args[0]].children[0]); val dst = fn.reg(); var op = 42;
                if (name == "cvtFloat") { op = 43; } if (name == "cvtDouble") { op = 44; } fn.emit(op,[dst,src]); return dst;
            }
            return self.call_expression(fn,env,c[0],args);
        }
        if (tag == "ESubscript") {
            val callee = self.checked.tree.nodes[c[0]];
            if (callee.tag == "EVar") {
                if (self.constructors.get(callee.text) >= 0 and env.names.get(callee.text) < 0) { return self.expression(fn,env,c[0]); }
                val binding = env.names.get(callee.text);
                if (binding >= 0) {
                    val value = env.bindings.items[binding];
                    if (value.tag == "global" and self.image.globals.items[value.children[0]+1].children[1] == 2) { return self.expression(fn,env,c[0]); }
                }
            }
            val indices = self.checked.tree.nodes[c[1]].children;
            if (indices.length() != 1) { self.fail("Unsupported VM generic function value"); return 0; }
            val base = self.expression(fn,env,c[0]); val offset = self.expression(fn,env,indices[0]); val reg = fn.reg(); fn.emit(26,[reg,base,offset]); return reg;
        }
        if (tag == "EFieldAccess") {
            val value = self.expression(fn,env,c[0]);
            # Resolving the receiver can grow and replace the type arena array.
            val owner_type = self.typ(c[0],env);
            val owner = self.checked.types.items[owner_type]; val fields = self.fields(owner.text);
            for (i in 0:fields.length()) {
                if (self.checked.tree.nodes[fields[i]].text == node.text) { val reg = fn.reg(); fn.emit(24,[reg,value,i]); return reg; }
            }
            if (owner.tag == "Array" and node.text == "iter") { self.array_iterator(); }
            if (owner.tag == "Unknown") { self.fail("VM member access requires a resolved receiver type"); return 0; }
            return self.method(fn,value,node.text);
        }
        if (tag == "EBinOp") {
            if (node.text == "Pipe") {
                val value = self.expression(fn,env,c[0]); val target = self.expression(fn,env,c[1]);
                if (self.proven_arity(c[1],env)) { return self.apply(fn,target,[value],self.arity(c[1],env),self.type_arity(self.typ(c[1],env))); }
                return self.dynamic_apply(fn,target,[value],self.type_arity(self.typ(c[1],env)));
            }
            if (node.text == "And" or node.text == "Or") {
                val left = self.expression(fn,env,c[0]); val reg = fn.reg(); val branch = fn.label(); val end = fn.label();
                fn.emit(4,[reg,left]); fn.emit(12,[left,branch]);
                if (node.text == "Or") { fn.emit(11,[end]); fn.mark(branch); }
                val right = self.expression(fn,env,c[1]); fn.emit(4,[reg,right]);
                if (node.text == "And") { fn.mark(branch); } fn.mark(end); return reg;
            }
            val typ = self.typ(c[0],env); val method = support.binary_method(node.text);
            if (method != "" and self.overload(typ,method)) {
                val target = self.method(fn,self.expression(fn,env,c[0]),method); return fn.call(target,[self.expression(fn,env,c[1])]);
            }
            val left = self.expression(fn,env,c[0]); val right = self.expression(fn,env,c[1]);
            if (node.text == "GtGt" and self.checked.types.items[typ].tag == "Func") { return self.compose(fn,left,right,self.type_arity(typ),self.type_arity(self.typ(c[1],env))); }
            val reg = fn.reg();
            var cmp = 0;
            if (node.text == "Lt") { cmp = 1; } if (node.text == "Le") { cmp = 2; } if (node.text == "Gt") { cmp = 3; }
            if (node.text == "Ge") { cmp = 4; } if (node.text == "Eq") { cmp = 5; } if (node.text == "Ne") { cmp = 6; }
            if (cmp > 0) { fn.emit(9,[cmp,reg,left,right]); return reg; }
            var op = 0;
            if (node.text == "Add") { op = 5; if (typ == 2) { op = 30; } if (typ == 3) { op = 35; } if (typ == 5) { op = 40; } if (typ == 0) { op = 46; } }
            if (node.text == "Sub") { op = 6; if (typ == 2) { op = 31; } if (typ == 3) { op = 36; } }
            if (node.text == "Mul") { op = 7; if (typ == 2) { op = 32; } if (typ == 3) { op = 37; } if (typ == 0) { op = 48; } }
            if (node.text == "Div") { op = 8; if (typ == 2) { op = 33; } if (typ == 3) { op = 38; } }
            if (node.text == "Mod") { op = 29; if (typ == 5) { op = 41; } }
            if (node.text == "BitAnd") { op = 51; } if (node.text == "BitOr") { op = 52; } if (node.text == "BitXor") { op = 53; }
            if (node.text == "Shl") { op = 54; } if (node.text == "GtGt") { op = 55; }
            if (op == 0) { self.fail("Unsupported VM binary operator: "+node.text); return 0; }
            fn.emit(op,[reg,left,right]); return reg;
        }
        self.fail("Unsupported VM expression: "+tag); return 0;
    }
    def block(var self : Self, fn : Function, env : Env, index : Int, top : Bool) : Unit {
        val statements = self.checked.tree.nodes[index].children;
        var start = 0;
        if (top and index == self.checked.tree.root and self.stub_count > 0) { start = self.stub_count; }
        for (i in start:statements.length()) {
            if (debug.enabled()) { debug.mark("block stmt " + self.checked.tree.nodes[statements[i]].tag); }
            if (self.image.error == "") { self.statement(fn,env,statements[i],top); }
        }
    }
    def statement(var self : Self, fn : Function, env : Env, index : Int, top : Bool) : Unit {
        val node = self.checked.tree.nodes[index]; val tag = node.tag; val c = node.children;
        if (tag == "SPrint" or tag == "SExpr" or tag == "SReturn") {
            val value = self.expression(fn,env,c[0]);
            if (tag == "SPrint") { fn.emit(15,[value]); } if (tag == "SReturn") { fn.emit(14,[value]); } return unit;
        }
        if (tag == "SVar") {
            val value = self.checked.tree.nodes[c[2]];
            if (not top) {
                val slot = fn.reg(); var kind = "local";
                if (fn.captured.get(node.text) >= 0) { kind = "cell"; fn.emit(19,[slot]); }
                var typ = 0; val annotation = self.checked.tree.nodes[c[1]];
                if (annotation.tag == "Some") { typ = self.annotation(annotation.children[0],0); }
                if (typ == 0 and value.tag == "Some") { typ = self.typ(value.children[0],env); }
                if (value.tag == "Some") {
                    if (debug.enabled()) { debug.mark("svar expression " + node.text); }
                    val result = self.expression(fn,env,value.children[0]); var op = 4; if (kind == "cell") { op = 21; }
                    if (debug.enabled()) { debug.mark("svar expression done " + node.text); }
                    fn.emit(op,[slot,result]);
                }
                env.bind(node.text,kind,slot,typ);
            } else {
                if (value.tag == "Some") {
                    val initial = self.expression(fn,env,value.children[0]); self.bind_global(env,node.text); self.store(fn,env,node.text,initial);
                } else { self.bind_global(env,node.text); }
            }
            if (value.tag == "Some") {
                if (debug.enabled()) { debug.mark("svar arity " + node.text); }
                var arity = self.arity(value.children[0],env);
                if (debug.enabled()) { debug.mark("svar arity done " + node.text); }
                if (self.checked.tree.nodes[c[0]].tag == "Mutable") {
                    val binding = env.names.get(node.text); if (binding >= 0) { arity = self.type_arity(env.bindings.items[binding].children[1]); }
                }
                if (arity >= 0) { env.arities.put(node.text,arity); }
                if (self.checked.tree.nodes[c[0]].tag == "Immutable") { val source = self.source(value.children[0],env,0); if (source >= 0) { env.sources.put(node.text,source); } }
            }
            return unit;
        }
        if (tag == "SAssign") {
            self.store(fn,env,node.text,self.expression(fn,env,c[0])); env.sources.put(node.text,-1); env.arities.put(node.text,-1); return unit;
        }
        if (tag == "SCompoundAssign") {
            val target = self.checked.tree.nodes[c[0]];
            var receiver = -1; var offset = -1; val old = fn.reg();
            if (target.tag == "EVar") { fn.emit(4,[old,self.load(fn,env,target.text)]); }
            if (target.tag == "EFieldAccess") {
                receiver = self.expression(fn,env,target.children[0]);
                val owner = self.checked.types.items[self.typ(target.children[0],env)]; val fields = self.fields(owner.text);
                for (i in 0:fields.length()) { if (self.checked.tree.nodes[fields[i]].text == target.text) { offset = i; } }
                if (offset < 0) { self.fail("Unknown VM field assignment: "+target.text); return unit; }
                fn.emit(24,[old,receiver,offset]);
            }
            if (target.tag == "ESubscript") {
                receiver = self.expression(fn,env,target.children[0]);
                offset = self.expression(fn,env,self.checked.tree.nodes[target.children[1]].children[0]);
                fn.emit(26,[old,receiver,offset]);
            }
            val typ = self.typ(c[0],env); var method = -1;
            if (self.overload(typ,"__add__")) { method = self.method(fn,old,"__add__"); }
            val right = self.expression(fn,env,c[1]); var value = -1;
            if (method >= 0) { value = fn.call(method,[right]); }
            else {
                value = fn.reg(); var op = 5;
                if (typ == 2) { op = 30; } if (typ == 3) { op = 35; } if (typ == 5) { op = 40; } if (typ == 0) { op = 46; }
                fn.emit(op,[value,old,right]);
            }
            if (target.tag == "EVar") {
                self.store(fn,env,target.text,value); env.sources.put(target.text,-1); env.arities.put(target.text,-1);
            }
            if (target.tag == "EFieldAccess") { fn.emit(47,[receiver,offset,value]); }
            if (target.tag == "ESubscript") { fn.emit(27,[receiver,offset,value]); }
            return unit;
        }
        if (tag == "SIf") {
            val otherwise = fn.label(); val end = fn.label(); val condition = self.expression(fn,env,c[0]); fn.emit(12,[condition,otherwise]);
            self.block(fn,env.copy(),c[1],false); fn.emit(11,[end]); fn.mark(otherwise);
            val branch = self.checked.tree.nodes[c[2]]; if (branch.tag == "Some") { self.block(fn,env.copy(),branch.children[0],false); }
            fn.mark(end); return unit;
        }
        if (tag == "SWhile") {
            val start = fn.label(); val end = fn.label(); fn.mark(start); val condition = self.expression(fn,env,c[0]); fn.emit(12,[condition,end]);
            val old_break = fn.break_label; val old_continue = fn.continue_label; fn.break_label = end; fn.continue_label = start;
            self.block(fn,env.copy(),c[1],false); fn.break_label = old_break; fn.continue_label = old_continue;
            fn.emit(11,[start]); fn.mark(end); return unit;
        }
        if (tag == "SFor") {
            val iterable = self.checked.tree.nodes[c[0]]; val scope = env.copy(); val start = fn.label(); val advance = fn.label(); val end = fn.label();
            val old_break = fn.break_label; val old_continue = fn.continue_label;
            fn.break_label = end; fn.continue_label = advance;
            if (iterable.tag == "ForRange") {
                val first = self.expression(fn,env,iterable.children[0]); val stop = self.expression(fn,env,iterable.children[1]);
                val step_node = self.checked.tree.nodes[iterable.children[2]]; var step = 0;
                if (step_node.tag == "Some") { step = self.expression(fn,env,step_node.children[0]); } else { step = fn.load_int(1); }
                val loop = fn.reg(); fn.emit(4,[loop,first]); val zero = fn.load_int(0); val positive = fn.reg(); val condition = fn.reg(); val negative = fn.label(); val ready = fn.label();
                fn.mark(start); fn.emit(9,[1,positive,zero,step]); fn.emit(12,[positive,negative]);
                fn.emit(9,[1,condition,loop,stop]); fn.emit(11,[ready]); fn.mark(negative); fn.emit(9,[1,condition,stop,loop]); fn.mark(ready); fn.emit(12,[condition,end]);
                if (fn.captured.get(node.text) >= 0) { val cell = fn.reg(); fn.emit(19,[cell]); fn.emit(21,[cell,loop]); scope.bind(node.text,"cell",cell,1); }
                else { scope.bind(node.text,"local",loop,1); }
                self.block(fn,scope,c[1],false); fn.mark(advance); fn.emit(5,[loop,loop,step]); fn.emit(11,[start]);
            } else {
                val expr = iterable.children[0]; val value = self.expression(fn,env,expr); val typ = self.checked.types.items[self.typ(expr,env)];
                if (typ.tag == "Array") { self.array_iterator(); }
                val iterator = fn.call(self.method(fn,value,"iter"),new Array[Int](0));
                fn.mark(start); val condition = fn.call(self.method(fn,iterator,"has_next"),new Array[Int](0)); fn.emit(12,[condition,end]);
                val item = fn.call(self.method(fn,iterator,"next"),new Array[Int](0));
                var item_type = 0; if (typ.tag == "Array") { item_type = typ.children[0]; }
                if (fn.captured.get(node.text) >= 0) { val cell = fn.reg(); fn.emit(19,[cell]); fn.emit(21,[cell,item]); scope.bind(node.text,"cell",cell,item_type); }
                else { scope.bind(node.text,"local",item,item_type); }
                self.block(fn,scope,c[1],false); fn.mark(advance); fn.emit(11,[start]);
            }
            fn.mark(end); fn.break_label = old_break; fn.continue_label = old_continue; return unit;
        }
        if (tag == "SBreak") { fn.emit(11,[fn.break_label]); return unit; }
        if (tag == "SContinue") { fn.emit(11,[fn.continue_label]); return unit; }
        if (tag == "SSubscriptAssign") {
            if (self.overload(self.typ(c[0],env),"__setitem__")) {
                val target = self.method(fn,self.expression(fn,env,c[0]),"__setitem__");
                val offset = self.expression(fn,env,c[1]); val value = self.expression(fn,env,c[2]); fn.call(target,[offset,value]); return unit;
            }
            val array = self.expression(fn,env,c[0]); val offset = self.expression(fn,env,c[1]); val value = self.expression(fn,env,c[2]); fn.emit(27,[array,offset,value]); return unit;
        }
        if (tag == "SFieldAssign") {
            val owner = self.checked.types.items[self.typ(c[0],env)]; val fields = self.fields(owner.text);
            val receiver = self.expression(fn,env,c[0]); val value = self.expression(fn,env,c[1]);
            for (i in 0:fields.length()) { if (self.checked.tree.nodes[fields[i]].text == node.text) { fn.emit(47,[receiver,i,value]); return unit; } }
            self.fail("Unknown VM field assignment: "+node.text); return unit;
        }
        if (tag == "SMatch") {
            val value = self.expression(fn,env,c[0]); val type_id = fn.reg(); fn.emit(49,[type_id,value]);
            val cases = self.checked.tree.nodes[c[1]].children; val end = fn.label();
            for (i in 0:cases.length()) {
                val branch = self.checked.tree.nodes[cases[i]]; val pattern = self.checked.tree.nodes[branch.children[0]];
                val ctor = self.constructors.get(pattern.text);
                if (ctor < 0) { self.fail("Unknown VM match constructor: "+pattern.text); return unit; }
                val next = fn.label();
                if (i < cases.length()-1) { val expected = fn.load_int(ctor); val condition = fn.reg(); fn.emit(9,[5,condition,type_id,expected]); fn.emit(12,[condition,next]); }
                val scope = env.copy(); val fields = self.runtime_types.items[ctor+1].children; val bindings = self.checked.tree.nodes[pattern.children[0]].children;
                for (j in 0:bindings.length()) {
                    val binding = self.checked.tree.nodes[bindings[j]];
                    for (k in 0:fields.length()) {
                        val field = self.checked.tree.nodes[fields[k]];
                        if (field.text == binding.text) {
                            val reg = fn.reg(); fn.emit(24,[reg,value,k]); val name = self.checked.tree.nodes[binding.children[0]].text; val typ = self.annotation(field.children[1],0);
                            if (fn.captured.get(name) >= 0) { val cell = fn.reg(); fn.emit(19,[cell]); fn.emit(21,[cell,reg]); scope.bind(name,"cell",cell,typ); }
                            else { scope.bind(name,"local",reg,typ); }
                        }
                    }
                }
                self.block(fn,scope,branch.children[1],false); fn.emit(11,[end]); fn.mark(next);
            }
            fn.mark(end); return unit;
        }
        if (tag == "SDef") {
            if (not top) {
                val cell = fn.reg(); fn.emit(19,[cell]); env.bind(node.text,"cell",cell,0);
                env.arities.put(node.text,self.checked.tree.nodes[c[0]].children.length());
                env.sources.put(node.text,index);
                val closure = self.closure(fn,env,self.checked.tree.nodes[c[0]].children,c[2],false,node.text); fn.emit(21,[cell,closure]);
            } else { self.bind_global(env,node.text); }
            return unit;
        }
        if (tag == "SGenericDef" and tensor.template(self.checked.tree.nodes, index)) { return unit; }
        if (top and (tag == "SGenericDef" or tag == "SExternDef")) { self.bind_global(env,node.text); return unit; }
        if (tag == "SExternDef" or tag == "STypeAlias" or tag == "SRecordDef" or tag == "SVariantDef" or tag == "SEnumDef" or tag == "STraitDef" or tag == "SImplementDef" or tag == "STraitImplementDef" or tag == "SGenericDef") { return unit; }
        self.fail("Unsupported VM statement: "+tag);
    }
    def function_env(self : Self, owner_name : String, declaration : Int) : Env {
        if (owner_name == "" and declaration >= 0) { return self.globals_at(declaration); }
        return self.globals.copy();
    }
    def emit_function(var self : Self, id : Int, name : String, params : Int, body : Int, owner_name : String) : Unit {
        val parameters = self.checked.tree.nodes[params].children; val fn = function(self.image,parameters.length());
        # AD signatures are checked from ordinary generic extern declarations.
        # The runtime primitive is lowered here, independently of type checking.
        if (str.starts_with(owner_name,"@autodiff:")) {
            val mode = bc.integer(str.substring(owner_name,10,str.length(owner_name)-10));
            val result = fn.reg(); var second = 0; if (parameters.length() > 1) { second = 1; }
            fn.emit(63,[result,mode,0,second]); self.image.minor = 2;
            fn.emit(14,[result]); fn.finish(id,name,parameters.length(),0); return unit;
        }
        # Put task instructions in real function bodies so aliases, higher-order
        # calls and partial application use the same implementation as direct calls.
        var task_op = -1;
        if (owner_name == "") {
            if (name == "__mod_std__task__spawn" or name == "__mod_std__task__spawn_value") { task_op = 57; }
            if (name == "__mod_std__task__spawn_shared") { task_op = 105; }
            if (name == "__mod_std__task__join") { task_op = 58; }
            if (name == "__mod_std__task__cancel") { task_op = 59; }
            if (name == "__mod_std__task__cancelled") { task_op = 60; }
            if (name == "__mod_std__task__error") { task_op = 61; }
            # 62..95 are reserved for Tensor; channels occupy 96..104,
            # and 105 is the provisional shared task initial.
            if (name == "__mod_std__task__send") { task_op = 96; }
            if (name == "__mod_std__task__try_send") { task_op = 97; }
            if (name == "__mod_std__task__receive") { task_op = 98; }
            if (name == "__mod_std__task__try_receive") { task_op = 99; }
            if (name == "__mod_std__task__emit") { task_op = 100; }
            if (name == "__mod_std__task__try_emit") { task_op = 101; }
            if (name == "__mod_std__task__recv") { task_op = 102; }
            if (name == "__mod_std__task__try_recv") { task_op = 103; }
            if (name == "__mod_std__task__close_input") { task_op = 104; }
            if (name == "__mod_std__task__join_result") { task_op = 106; }
            if (name == "__mod_std__task__try_join") { task_op = 107; }
            if (name == "__mod_std__task__fail") { task_op = 108; }
            if (name == "__mod_std__task__send_result") { task_op = 109; }
            if (name == "__mod_std__task__try_send_result") { task_op = 110; }
            if (name == "__mod_std__task__receive_result") { task_op = 111; }
            if (name == "__mod_std__task__try_receive_result") { task_op = 112; }
            if (name == "__mod_std__task__emit_result") { task_op = 113; }
            if (name == "__mod_std__task__try_emit_result") { task_op = 114; }
            if (name == "__mod_std__task__recv_result") { task_op = 115; }
            if (name == "__mod_std__task__try_recv_result") { task_op = 116; }
            if (name == "__mod_std__task__spawn_with") { task_op = 117; }
        }
        if (task_op >= 0) {
            var arity = 1;
            var two_args = false;
            if (task_op == 117) { arity = 3; }
            if (task_op == 57 or task_op == 105 or task_op == 96 or task_op == 97 or task_op == 100 or task_op == 101 or task_op == 108 or task_op == 109 or task_op == 110 or task_op == 113 or task_op == 114) { arity = 2; two_args = true; }
            if (parameters.length() != arity) { self.fail("Invalid std.task intrinsic signature: "+name); return unit; }
            val result = fn.reg();
            if (task_op == 117) { fn.emit(task_op,[result,0,1,2]); }
            if (task_op != 117) {
                if (two_args) { fn.emit(task_op,[result,0,1]); }
                else { fn.emit(task_op,[result,0]); }
            }
            fn.emit(14,[result]); fn.finish(id,name,arity,0); return unit;
        }
        val declaration = self.globals.sources.get(name);
        if (debug.enabled()) { debug.mark("fn setup " + name + " source " + ("%d" % (declaration,))); }
        var env = self.function_env(owner_name, declaration);
        self.captures(fn,body,false);
        if (debug.enabled()) { debug.mark("fn captures " + name); }
        var owner = 0; var start = 0; var captures = 0;
        if (owner_name != "") { var tag = "Record"; if (self.variants.get(owner_name) >= 0) { tag = "Variant"; } owner = self.type_id(tag,owner_name,new Array[Int](0)); }
        if (owner_name != "") {
            start = 1; captures = 1; val receiver = self.checked.tree.nodes[parameters[0]];
            env.bind(receiver.text,"cell",parameters.length()-1,owner);
        }
        for (i in start:parameters.length()) {
            val param = self.checked.tree.nodes[parameters[i]];
            if (debug.enabled()) { debug.mark("fn param " + name + " " + param.text); }
            val typ = self.annotation(param.children[1],owner);
            if (fn.captured.get(param.text) >= 0) {
                val cell = fn.reg(); fn.emit(19,[cell]); fn.emit(21,[cell,i-start]); env.bind(param.text,"cell",cell,typ);
            } else { env.bind(param.text,"local",i-start,typ); }
        }
        if (debug.enabled()) { debug.mark("fn body " + name); }
        self.block(fn,env,body,false); fn.finish(id,name,parameters.length()-start,captures);
    }
    def generate(var self : Self) : String {
        val watch = debug.stopwatch("codegen");
        self.image.string("<main>"); self.declarations(); self.collect_constructor_globals();
        watch.mark("declarations");
        for (i in 1:self.functions.count) {
            val fn = self.functions.items[i];
            if (debug.enabled()) {
                debug.mark("emit function " + fn.text);
                val before = debug.clock_ms();
                self.emit_function(fn.children[0],fn.text,fn.children[1],fn.children[2],fn.tag);
                val elapsed = debug.clock_ms() - before;
                if (20 <= elapsed) { debug.mark("codegen function " + fn.text + " +" + ("%d" % (elapsed,)) + "ms"); }
            } else {
                self.emit_function(fn.children[0],fn.text,fn.children[1],fn.children[2],fn.tag);
            }
        }
        watch.mark("functions");
        var entry_id = 0;
        if (self.precompiled) { entry_id = self.image.code_id(); }
        val entry = function(self.image,0);
        if (self.precompiled and self.globals.names.get("__stdlib_init") >= 0) {
            val init = self.load(entry,self.globals_at(-1),"__stdlib_init");
            entry.call(init,new Array[Int](0));
        }
        self.captures(entry,self.checked.tree.root,false);
        watch.mark("entry captures");
        val entry_env = self.globals_at(-1);
        watch.mark("entry globals");
        self.block(entry,entry_env,self.checked.tree.root,true);
        watch.mark("entry block");
        entry.finish(entry_id,"<entry>",0,0);
        watch.mark("entry");
        if (not self.precompiled) {
            # Keep the historical entry-first layout for whole-program compiles.
            val last = self.image.codes[self.image.code_count-1];
            for (i in 1:self.image.code_count) { val position = self.image.code_count-i; self.image.codes[position] = self.image.codes[position-1]; }
            self.image.codes[0] = last;
            self.image.entry_code = 0;
        } else {
            self.image.entry_code = entry_id;
        }
        watch.mark("reorder");
        if (self.image.error != "") { return ""; }
        val bytes = self.image.encode("<main>");
        watch.mark("encode");
        watch.finish();
        return bytes;
    }
}

export record Result { bytes : String, error : String }

export record Captured {
    result : Result,
    base : codegen_cache.GeneratorBase
}

export def capture_base(checked : checker.CheckResult) : Captured {
    val generator = Generator(checked,bc.image(),environment(),support.table(),support.table(),support.table(),support.table(),support.table(),ast.nodes(),ast.arena(),ast.arena(),ast.arena(),0,0,false);
    if (checked.error != "") { return Captured(Result("",checked.error), codegen_cache.empty_base()); }
    generator.image.string("<main>"); generator.declarations(); generator.collect_constructor_globals();
    for (i in 1:generator.functions.count) {
        val fn = generator.functions.items[i];
        generator.emit_function(fn.children[0],fn.text,fn.children[1],fn.children[2],fn.tag);
    }
    # Preserve stdlib top-level initialization as code 0 and expose it to the
    # user entry through a zero-argument function global.
    val init = function(generator.image,0);
    generator.captures(init,generator.checked.tree.root,false);
    generator.block(init,generator.globals_at(-1),generator.checked.tree.root,true);
    init.finish(0,"<stdlib_init>",0,0);
    val init_slot = generator.image.global("__stdlib_init",false,2,0);
    generator.globals.bind("__stdlib_init","global",init_slot,0);
    generator.image.entry_code = 0;
    val base = codegen_cache.GeneratorBase(generator.image, generator.globals.names, generator.globals.bindings,
        generator.globals.arities, generator.globals.sources, generator.records, generator.variants,
        generator.constructors, generator.aliases, generator.methods, generator.runtime_types, generator.lambda_id);
    return Captured(Result("",generator.image.error), base);
}

export def generate_with_base(checked : checker.CheckResult, base : codegen_cache.GeneratorBase, stub_count : Int) : Result {
    val generator = Generator(checked, base.image, Env(base.names,base.bindings,base.arities,base.sources),
        base.records, base.constructors, base.variants, base.aliases,
        support.table(), ast.nodes(), base.methods, ast.arena(), base.runtime_types, base.lambda_id, stub_count, true);
    if (checked.error != "") { return Result("",checked.error); }
    val bytes = generator.generate(); return Result(bytes,generator.image.error);
}

export def generate(checked : checker.CheckResult) : Result {
    val generator = Generator(checked,bc.image(),environment(),support.table(),support.table(),support.table(),support.table(),support.table(),ast.nodes(),ast.arena(),ast.arena(),ast.arena(),0,0,false);
    if (checked.error != "") { return Result("",checked.error); }
    val bytes = generator.generate(); return Result(bytes,generator.image.error);
}
