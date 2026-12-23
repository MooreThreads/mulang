module new_compiler.metadata_ast;
import new_parser.ast as ast;
import new_parser.library as library;
import new_parser.parser as parser;
import new_parser.type_support as support;

record Builder { var items : Array[ast.Node], var count : Int }
def builder() : Builder { return Builder(new Array[ast.Node](64, ast.Node("", "", new Array[Int](0))), 0); }
def push(var b : Builder, tag : String, text : String, children : Array[Int]) : Int {
    if (b.count == b.items.length()) { val grown = new Array[ast.Node](b.count*2+16, ast.Node("", "", new Array[Int](0))); for (i in 0:b.count) { grown[i]=b.items[i]; } b.items=grown; }
    val i=b.count; b.items[i]=ast.Node(tag,text,children); b.count+=1; return i;
}
def none(var b : Builder) : Int { return push(b,"None","",new Array[Int](0)); }
export record Metadata { nodes : Array[ast.Node], root : Int, records : support.IntTable, variants : support.IntTable, methods : ast.Arena }
def at(values : Array[Int], index : Int) : Int { if (0 <= index and index < values.length()) { return values[index]; } return 0; }
def type_node(var b : Builder, lib : library.Library, id : Int) : Int {
    if (id == 1) { return push(b,"TIntType","",new Array[Int](0)); }
    if (id == 2) { return push(b,"TFloatType","",new Array[Int](0)); }
    if (id == 3) { return push(b,"TDoubleType","",new Array[Int](0)); }
    if (id == 4) { return push(b,"TBoolType","",new Array[Int](0)); }
    if (id == 5) { return push(b,"TStringType","",new Array[Int](0)); }
    if (id == 6) { return push(b,"TUnitType","",new Array[Int](0)); }
    if (0 <= id and id < lib.types.count) {
        val n=lib.types.items[id];
        if (n.tag=="Record" or n.tag=="Variant" or n.tag=="Trait") { return push(b,"TNamedType",n.text,new Array[Int](0)); }
        if (n.tag=="Array" and 0<n.children.length()) { return push(b,"TArrayType","",[type_node(b,lib,n.children[0])]); }
    }
    return push(b,"TUnitType","",new Array[Int](0));
}
def params(var b : Builder, lib : library.Library, names : Array[String], types : Array[Int], self : Bool) : Int {
    val list=ast.nodes();
    if (self) { list.push(push(b,"Param","self",[push(b,"Immutable","",new Array[Int](0)),push(b,"TNamedType","Self",new Array[Int](0))])); }
    for (i in 0:names.length()) { list.push(push(b,"Param",names[i],[push(b,"Immutable","",new Array[Int](0)),type_node(b,lib,at(types,i))])); }
    return push(b,"List","",list.array());
}
export def build(lib : library.Library) : Metadata {
    val b=builder(); val decls=ast.nodes(); val records=support.table(); val variants=support.table(); val methods=ast.arena();
    for (i in 0:lib.descriptors.length()) { val d=lib.descriptors[i];
        if (d.kind=="record") { val fields=ast.nodes(); for (j in 0:d.member_names.length()) { fields.push(push(b,"Field",d.member_names[j],[push(b,"Immutable","",new Array[Int](0)),type_node(b,lib,at(d.member_types,j))])); }
            val n=push(b,"SRecordDef",d.name,[push(b,"List","",new Array[Int](0)),push(b,"List","",fields.array())]); records.put(d.name,n); decls.push(n); }
    }
    for (i in 0:lib.descriptors.length()) { val d=lib.descriptors[i];
        if (d.kind=="constructor" and variants.get(d.owner)<0) { val ctors=ast.nodes(); val seen_ctors=support.table();
            for (k in 0:lib.descriptors.length()) { val c=lib.descriptors[k]; if (c.kind=="constructor" and c.owner==d.owner and seen_ctors.get(c.name)<0) { seen_ctors.put(c.name,1); val fields=ast.nodes(); for (j in 0:c.member_names.length()) { fields.push(push(b,"Field",c.member_names[j],[push(b,"Immutable","",new Array[Int](0)),type_node(b,lib,at(c.member_types,j))])); } ctors.push(push(b,"Constructor",c.name,[push(b,"List","",fields.array())])); } }
            val n=push(b,"SVariantDef",d.owner,[push(b,"List","",new Array[Int](0)),push(b,"List","",ctors.array())]); variants.put(d.owner,n); decls.push(n); }
    }
    for (i in 0:lib.descriptors.length()) { val d=lib.descriptors[i];
        if (d.kind=="trait") { val sigs=ast.nodes(); for (j in 0:d.member_names.length()) { val ar=at(d.member_arities,j); val names=new Array[String](ar,"_"); val types=new Array[Int](ar,0); val ps=params(b,lib,names,types,true); val res=push(b,"Some","",[type_node(b,lib,at(d.member_types,j))]); sigs.push(push(b,"MethodSig",d.member_names[j],[ps,res])); } decls.push(push(b,"STraitDef",d.name,[push(b,"List","",new Array[Int](0)),push(b,"List","",sigs.array())])); }
    }
    for (i in 0:lib.descriptors.length()) { val d=lib.descriptors[i];
        if (d.kind=="method") { val ar=d.parameter_count; val names=new Array[String](ar,"_"); val ps=params(b,lib,names,d.field_types,true); val res=push(b,"Some","",[type_node(b,lib,d.type_id)]); val m=push(b,"Method",d.name,[ps,res,none(b)]);
            var code=0; for (k in 0:lib.symbols.length()) { val s=lib.symbols[k]; if (s.kind=="method" and s.module_name==d.owner and s.name==d.name) { code=s.code_id; } }
            decls.push(push(b,"SImplementDef",d.owner,[push(b,"List","",new Array[Int](0)),push(b,"List","",[m])])); methods.node(d.owner,d.name,[code,m]); }
    }
    val root=push(b,"List","",decls.array()); val nodes=new Array[ast.Node](b.count,ast.Node("", "", new Array[Int](0))); for (i in 0:b.count) { nodes[i]=b.items[i]; }
    return Metadata(nodes,root,records,variants,methods);
}
export def empty() : Metadata { val b=builder(); return Metadata(b.items,push(b,"List","",new Array[Int](0)),support.table(),support.table(),ast.arena()); }
export def count(m : Metadata) : Int { return m.nodes[m.root].children.length(); }
export def combine(meta : Metadata, user : parser.ParseResult) : parser.ParseResult {
    val off=meta.nodes.length(); val total=off+user.nodes.length()+1; val nodes=new Array[ast.Node](total,ast.Node("", "", new Array[Int](0)));
    for (i in 0:meta.nodes.length()) { nodes[i]=meta.nodes[i]; }
    for (i in 0:user.nodes.length()) { val n=user.nodes[i]; val ch=new Array[Int](n.children.length(),0); for (j in 0:n.children.length()) { ch[j]=n.children[j]+off; } nodes[off+i]=ast.Node(n.tag,n.text,ch); }
    val decls=new Array[Int](meta.nodes[meta.root].children.length()+user.nodes[user.root].children.length(),0); var c=0;
    for (i in 0:meta.nodes[meta.root].children.length()) { decls[c]=meta.nodes[meta.root].children[i]; c+=1; }
    for (i in 0:user.nodes[user.root].children.length()) { decls[c]=user.nodes[user.root].children[i]+off; c+=1; }
    val root=off+user.nodes.length(); nodes[root]=ast.Node("List","",decls); return parser.ParseResult(nodes,root,user.error,user.line,user.column);
}
