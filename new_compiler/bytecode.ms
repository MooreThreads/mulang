module new_compiler.bytecode;

import std.binary as binary;
import std.string as str;
import new_parser.ast as ast;
import new_parser.type_support as support;

export def integer(text : String) : Int {
    var start = 0; var sign = 1; var value = 0;
    if (str.starts_with(text, "-")) { start = 1; sign = -1; }
    for (i in start:str.length(text)) { value = value*10 + str.byte_at(text,i)-48; }
    return value*sign;
}

export record Buffer {
    var parts : Array[String],
    var count : Int,
    var length : Int
}
implement Buffer {
    def append(var self : Self, bytes : String) : Unit {
        if (str.length(bytes) == 0) { return unit; }
        if (self.count == self.parts.length()) {
            val grown = new Array[String](self.count*2+16);
            for (i in 0:self.count) { grown[i] = self.parts[i]; }
            self.parts = grown;
        }
        self.parts[self.count] = bytes; self.count += 1; self.length += str.length(bytes);
    }
    def u8(var self : Self, value : Int) : Unit { self.append(binary.byte(value & 255)); }
    def u16(var self : Self, value : Int) : Unit { self.append(str.substring(binary.int64_le(value),0,2)); }
    def u32(var self : Self, value : Int) : Unit { self.append(str.substring(binary.int64_le(value),0,4)); }
    def u64(var self : Self, value : Int) : Unit { self.append(binary.int64_le(value)); }
    def pad(var self : Self, offset : Int) : Unit {
        for (i in self.length:offset) { self.u8(0); }
    }
    def slice(self : Self, start : Int, count : Int) : String {
        if (count == 0) { return ""; }
        if (count == 1) { return self.parts[start]; }
        val left = count/2;
        return self.slice(start,left) + self.slice(start+left,count-left);
    }
    def bytes(self : Self) : String { return self.slice(0,self.count); }
}
export def buffer() : Buffer { return Buffer(new Array[String](16),0,0); }

export record Code {
    id : Int,
    name : String,
    flags : Int,
    registers : Int,
    params : Int,
    captures : Int,
    max_args : Int,
    constants : Array[Int],
    instructions : String
}
export def empty_code() : Code { return Code(0,"",0,0,0,0,0,new Array[Int](0),""); }

export record Image {
    strings : support.IntTable,
    constants : ast.Arena,
    globals : ast.Arena,
    lists : ast.Arena,
    types : ast.Arena,
    externs : ast.Arena,
    var codes : Array[Code],
    var code_count : Int,
    var next_code : Int,
    var entry_code : Int,
    var error : String,
    var minor : Int
}
export def image() : Image {
    return Image(support.table(),ast.arena(),ast.arena(),ast.arena(),ast.arena(),ast.arena(),new Array[Code](8,empty_code()),0,1,0,"",0);
}
implement Image {
    def fail(var self : Self, error : String) : Unit { if (self.error == "") { self.error = error; } }
    def string(var self : Self, value : String) : Int {
        val found = self.strings.get(value);
        if (found >= 0) { return found; }
        val id = self.strings.count; self.strings.put(value,id); return id;
    }
    def constant(var self : Self, tag : Int, payload : String) : Int {
        val name = "%d" % (tag,);
        for (i in 1:self.constants.count) {
            val node = self.constants.items[i];
            if (node.tag == name and node.text == payload) { return i-1; }
        }
        return self.constants.leaf(name,payload)-1;
    }
    def int_const(var self : Self, value : Int) : Int { return self.constant(5,binary.int64_le(value)); }
    def string_const(var self : Self, value : String) : Int {
        val bytes = buffer(); bytes.u32(self.string(value)); return self.constant(8,bytes.bytes());
    }
    def code_id(var self : Self) : Int { val id = self.next_code; self.next_code += 1; return id; }
    def add_code(var self : Self, code : Code) : Unit {
        if (self.code_count == self.codes.length()) {
            val grown = new Array[Code](self.code_count*2+8,empty_code());
            for (i in 0:self.code_count) { grown[i] = self.codes[i]; }
            self.codes = grown;
        }
        self.codes[self.code_count] = code; self.code_count += 1;
    }
    def global(var self : Self, name : String, mutable : Bool, kind : Int, reference : Int) : Int {
        for (i in 1:self.globals.count) { if (self.globals.items[i].text == name) { self.fail("Duplicate VM global binding: "+name); return -1; } }
        if (self.globals.count > 65536) { self.fail("VM global index limit exceeded"); return -1; }
        var flag = 0; if (mutable) { flag = 1; }
        return self.globals.node("",name,[flag,kind,reference])-1;
    }
    def string_pool(var self : Self) : String {
        val output = buffer(); val bytes = buffer(); output.u32(self.strings.count);
        for (i in 0:self.strings.count) { bytes.append(self.strings.keys[i]); }
        output.u32(bytes.length); var offset = 0;
        for (i in 0:self.strings.count) {
            output.u32(offset); output.u32(str.length(self.strings.keys[i])); offset += str.length(self.strings.keys[i]);
        }
        output.append(bytes.bytes()); return output.bytes();
    }
    def const_section(self : Self) : String {
        val output = buffer(); output.u32(self.constants.count-1);
        for (i in 1:self.constants.count) {
            val constant = self.constants.items[i];
            output.u8(integer(constant.tag)); output.u8(0); output.u16(0);
            output.u32(str.length(constant.text)); output.append(constant.text);
        }
        return output.bytes();
    }
    def code_section(var self : Self, offset : Int) : String {
        val output = buffer(); val bytes = buffer(); output.u32(self.code_count);
        var current = offset+4+self.code_count*56;
        for (i in 0:self.code_count) {
            val code = self.codes[i];
            if (code.registers > 65535 or code.params > 65535 or code.captures > 65535 or code.max_args > 65535) { self.fail("VM code object exceeds 16-bit limits"); }
            output.u32(code.id); output.u32(self.string(code.name)); output.u32(self.string(code.name)); output.u32(code.flags);
            output.u16(code.registers); output.u16(code.params); output.u16(code.captures); output.u16(0); output.u16(code.max_args); output.u16(0);
            output.u32(code.constants.length()); output.u32(str.length(code.instructions)); output.u32(current);
            output.u32(0); output.u32(0); output.u32(0); output.u32(current+4*code.constants.length());
            for (j in 0:code.constants.length()) { bytes.u32(code.constants[j]); }
            bytes.append(code.instructions); current += 4*code.constants.length()+str.length(code.instructions);
        }
        output.append(bytes.bytes()); return output.bytes();
    }
    def global_section(var self : Self) : String {
        val output = buffer(); output.u32(self.globals.count-1);
        for (i in 1:self.globals.count) {
            val global = self.globals.items[i]; output.u32(self.string(global.text));
            output.u16(global.children[0]); output.u16(global.children[1]); output.u32(global.children[2]);
        }
        return output.bytes();
    }
    # Runtime type nodes: text=name, children=[kind,field-list,method-list].
    # Field list contains string IDs; method list contains triples of IDs.
    def type_section(var self : Self, offset : Int) : String {
        val output = buffer(); val bytes = buffer(); output.u32(self.types.count-1);
        var current = offset+4+(self.types.count-1)*24;
        for (i in 1:self.types.count) {
            val typ = self.types.items[i]; val fields = self.lists.items[typ.children[1]].children; val methods = self.lists.items[typ.children[2]].children;
            if (fields.length() > 65535 or methods.length()/3 > 65535) { self.fail("VM type exceeds 16-bit limits"); }
            output.u32(i-1); output.u32(self.string(typ.text)); output.u16(fields.length()); output.u16(methods.length()/3);
            output.u32(current); output.u32(current+fields.length()*4); output.u16(typ.children[0]); output.u16(0);
            for (j in 0:fields.length()) { bytes.u32(fields[j]); }
            for (j in 0:methods.length()) { bytes.u32(methods[j]); }
            current += (fields.length()+methods.length())*4;
        }
        output.append(bytes.bytes()); return output.bytes();
    }
    # Extern nodes: text=module, tag=symbol, children=[return-tag,param-tags...].
    def extern_section(var self : Self, offset : Int) : String {
        val output = buffer(); val bytes = buffer(); output.u32(self.externs.count-1);
        var current = offset+4+(self.externs.count-1)*16;
        for (i in 1:self.externs.count) {
            val external = self.externs.items[i];
            if (external.children.length()-1 > 255) { self.fail("Too many extern parameters"); }
            output.u32(self.string(external.text)); output.u32(self.string(external.tag)); output.u8(external.children[0]); output.u8(external.children.length()-1); output.u16(0); output.u32(current);
            for (j in 1:external.children.length()) { bytes.u8(external.children[j]); }
            current += external.children.length()-1;
        }
        output.append(bytes.bytes()); return output.bytes();
    }
    def encode(var self : Self, module_name : String) : String {
        # Freeze string IDs before computing any section offsets.
        val module_id = self.string(module_name);
        for (i in 0:self.code_count) { self.string(self.codes[i].name); }
        for (i in 1:self.globals.count) { self.string(self.globals.items[i].text); }
        for (i in 1:self.types.count) { self.string(self.types.items[i].text); }
        for (i in 1:self.externs.count) { self.string(self.externs.items[i].text); self.string(self.externs.items[i].tag); }
        val strings = self.string_pool(); val constants = self.const_section(); val globals = self.global_section();
        var count = 5; if (self.types.count > 1) { count += 1; } if (self.externs.count > 1) { count += 1; }
        val offsets = new Array[Int](7); val sections = new Array[String](7); val kinds = [1,2,3,4,5,9,6];
        val counts = [self.strings.count,self.constants.count-1,self.types.count-1,self.code_count,self.globals.count-1,self.externs.count-1,1];
        var current = align8(44+count*20);
        for (i in 0:7) {
            if ((i != 2 or self.types.count > 1) and (i != 5 or self.externs.count > 1)) {
                offsets[i] = current;
                if (i == 0) { sections[i] = strings; }
                if (i == 1) { sections[i] = constants; }
                if (i == 2) { sections[i] = self.type_section(current); }
                if (i == 3) { sections[i] = self.code_section(current); }
                if (i == 4) { sections[i] = globals; }
                if (i == 5) { sections[i] = self.extern_section(current); }
                if (i == 6) { val entry = buffer(); entry.u32(self.entry_code); entry.u32(module_id); sections[i] = entry.bytes(); }
                current = align8(current+str.length(sections[i]));
            }
        }
        val output = buffer(); output.u32(1128418381); output.u16(1); output.u16(self.minor); output.u32(0); output.u16(count); output.u16(0);
        output.u32(offsets[0]); output.u32(str.length(strings)); output.u32(44); output.u64(offsets[6]+8); output.u64(0);
        for (i in 0:7) {
            if (offsets[i] > 0) {
                output.u16(kinds[i]); output.u16(1); output.u32(offsets[i]); output.u32(str.length(sections[i])); output.u32(counts[i]); output.u32(8);
            }
        }
        for (i in 0:7) { if (offsets[i] > 0) { output.pad(offsets[i]); output.append(sections[i]); } }
        if (self.error != "") { return ""; }
        return output.bytes();
    }
}

export def align8(value : Int) : Int { return (value+7)/8*8; }

# Instructions use the runtime opcode plus integer operands. Labels have opcode 0.
export def instruction_size(opcode : Int, operands : Array[Int]) : Int {
    if (opcode == 0) { return 0; }
    if (opcode == 11) { return 5; }
    if (opcode == 12) { return 7; }
    if (opcode == 9) { return 8; }
    if (opcode == 22 or opcode == 23) { return 9+(operands.length()-2)*2; }
    if (opcode == 50) { return 13; }
    if (opcode == 13 or opcode == 28 or opcode == 45) { return 1+(operands.length()+1)*2; }
    if (opcode == 25) { return 7; }
    return 1+operands.length()*2;
}
export def instructions(code : ast.Arena, image : Image) : String {
    val labels = support.table(); var pc = 0;
    for (i in 1:code.count) {
        val inst = code.items[i]; val opcode = integer(inst.tag);
        if (opcode == 0) { labels.put("%d" % (inst.children[0],),pc); }
        pc += instruction_size(opcode,inst.children);
    }
    val output = buffer(); pc = 0;
    for (i in 1:code.count) {
        val inst = code.items[i]; val op = integer(inst.tag); val args = inst.children; val size = instruction_size(op,args);
        if (op != 0) {
            output.u8(op);
            if (op == 11 or op == 12) {
                var label = args[0]; if (op == 12) { output.u16(args[0]); label = args[1]; }
                val target = labels.get("%d" % (label,));
                if (target < 0) { image.fail("Unknown VM jump label"); }
                output.u32(target-pc-size);
            } else {
                if (op == 9) { output.u8(args[0]); for (j in 1:args.length()) { output.u16(args[j]); } }
                else {
                    if (op == 22 or op == 23) {
                        output.u16(args[0]); output.u32(args[1]); output.u16(args.length()-2);
                        for (j in 2:args.length()) { output.u16(args[j]); }
                    } else {
                        if (op == 50) { output.u16(args[0]); output.u16(args[1]); output.u32(args[2]); output.u32(args[3]); }
                        else {
                            if (op == 25) { output.u16(args[0]); output.u16(args[1]); output.u8(args[2]); output.u8(0); }
                            else {
                                for (j in 0:args.length()) {
                                    output.u16(args[j]);
                                    if (op == 13 and j == 1) { output.u16(args.length()-2); }
                                    if ((op == 28 or op == 45) and j == 0) { output.u16(args.length()-1); }
                                }
                            }
                        }
                    }
                }
            }
        }
        pc += size;
    }
    return output.bytes();
}
