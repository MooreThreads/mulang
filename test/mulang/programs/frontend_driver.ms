# Internal batch driver for frozen parser/checker/linker regression data.
# Compiled by the self-hosted CLI; the test runner uses process isolation.
import std.fs as fs;
import std.io as io;
import std.process as process;
import std.string as str;
import std.binary as binary;
import std.test as test;
import new_parser.parser as parser;
import new_parser.lexer as lexer;
import new_parser.ast as ast;
import new_parser.typechecker as checker;
import new_parser.linker as linker;
import new_parser.link_support as support;
import new_compiler.bytecode as bc;

def driver_field(text : String) : String { return "%d\n" % (str.length(text),) + text; }
def driver_header(output : bc.Buffer, tag : String, text : String, children : Int) : Unit {
    output.append(driver_field(tag)); output.append(driver_field(text)); output.append(driver_field("%d" % (children,)));
}
def driver_canonical(nodes : Array[ast.Node], index : Int, output : bc.Buffer) : Unit {
    val node = nodes[index]; var text = node.text;
    # Historical snapshots encode += as read/add/write. Project only for this
    # comparison; driver_spec asserts the actual, unexpanded AST separately.
    if (node.tag == "SCompoundAssign") {
        val target = nodes[node.children[0]];
        if (target.tag == "EVar") { driver_header(output,"SAssign",target.text,1); }
        if (target.tag == "EFieldAccess") {
            driver_header(output,"SFieldAssign",target.text,2);
            driver_canonical(nodes,target.children[0],output);
        }
        if (target.tag == "ESubscript") {
            driver_header(output,"SSubscriptAssign","",3);
            driver_canonical(nodes,target.children[0],output);
            driver_canonical(nodes,nodes[target.children[1]].children[0],output);
        }
        driver_header(output,"EBinOp",node.text,2);
        driver_canonical(nodes,node.children[0],output); driver_canonical(nodes,node.children[1],output); return unit;
    }
    if (node.tag == "EInt" or node.tag == "ConstInt") { text = "%d" % (bc.integer(text),); }
    if (node.tag == "EFloat" or node.tag == "EDouble") { text = binary.float64_le(binary.float_literal(text)); }
    output.append(driver_field(node.tag)); output.append(driver_field(text)); output.append(driver_field("%d" % (node.children.length(),)));
    for (i in 0:node.children.length()) { driver_canonical(nodes,node.children[i],output); }
}
def driver_type_json(result : checker.CheckResult, index : Int) : String {
    val typ = result.types.items[index];
    if (typ.tag == "ConstInt") { return "[\"ConstInt\"," + typ.text + "]"; }
    var output = "[" + parser.quote(typ.tag) + ",[";
    if (typ.tag == "Record" or typ.tag == "Variant" or typ.tag == "Trait") { output = output + parser.quote(typ.text); }
    for (i in 0:typ.children.length()) {
        if (i > 0 or typ.tag == "Record" or typ.tag == "Variant" or typ.tag == "Trait") { output = output + ","; }
        output = output + driver_type_json(result,typ.children[i]);
    }
    return output + "]]";
}
def driver_bindings(checked : checker.CheckResult, data : support.Request, size : Int, label : String) : Unit {
    test.check(test.int,label + " binding count",size,checked.globals.count);
    for (i in 0:size) {
        val name = data.field(); val typ = data.field(); val mutable = data.field(); val initialized = data.field();
        val index = checked.globals.find(name);
        test.check_true(label + " binding " + name,index >= 0);
        val binding = checked.globals.items[index];
        test.check(test.string,label + " type of " + name,typ,driver_type_json(checked,binding.typ));
        test.check(test.bool,label + " mutability of " + name,mutable == "1",binding.mutable);
        test.check(test.bool,label + " initialization of " + name,initialized == "1",binding.initialized);
    }
}
def driver_semantic(data : support.Request) : Unit {
    var count = 0;
    while (data.position < str.length(data.text)) {
        val source = data.field(); val expected = data.field(); val size = bc.integer(data.field());
        val label = "checker case %d: " % (count,) + source;
        val parsed = parser.parse(source);
        test.check(test.string,label + " syntax","",parsed.error);
        val checked = checker.check(parsed);
        test.check(test.bool,label + " acceptance",expected == "ok",checked.error == "");
        if (expected == "ok") { driver_bindings(checked,data,size,label); }
        count += 1;
    }
    io.write_all("Checked %d semantic cases\n" % (count,));
}
def driver_syntax(data : support.Request) : Unit {
    var count = 0;
    while (data.position < str.length(data.text)) {
        val name = data.field(); val source = data.field(); val expected = data.field(); val tree = data.field();
        val parsed = parser.parse(source);
        test.check(test.bool,name + " acceptance",expected == "ok",parsed.error == "");
        if (expected == "ok") {
            val output = bc.buffer(); driver_canonical(parsed.nodes,parsed.root,output);
            test.check(test.string,name + " AST",tree,output.bytes());
        } else { test.check_true(name + " location",parsed.line >= 1 and parsed.column >= 1); }
        count += 1;
    }
    val location = parser.parse("# first line\nval x =\n;");
    test.check(test.int,"error line",3,location.line); test.check(test.int,"error column",1,location.column);
    io.write_all("Parsed %d golden samples\n" % (count,));
}
def driver_link(data : support.Request) : Unit {
    val mode = data.field(); val entry = data.field(); val size = bc.integer(data.field());
    val roots = new Array[String](size);
    for (i in 0:size) { roots[i] = data.field(); }
    val expected = data.field(); val tree = data.field();
    val result = linker.link(mode,entry,roots);
    test.check(test.bool,"module acceptance",expected == "ok",result.tree.error == "");
    if (expected == "ok") {
        val output = bc.buffer(); driver_canonical(result.tree.nodes,result.tree.root,output);
        test.check(test.string,"linked AST",tree,output.bytes());
    } else { test.check_true("module error category",result.module_error); }
    if (data.position < str.length(data.text)) {
        val checking = data.field();
        if (checking != "none") {
            val checked = checker.check(result.tree);
            test.check(test.bool,"module type acceptance",checking == "ok",checked.error == "");
            if (checking == "ok") { driver_bindings(checked,data,bc.integer(data.field()),"module"); }
        }
    }

}
def driver_spec() : Unit {
    val quote = "\"\"\"";
    val contents = ["","single line","\n  中文\n","\\n\\\" #;{}","a\"b\"\"c","\r\nx\r\n","\r","\t"];
    for (i in 0:contents.length()) {
        val scanner = lexer.lexer(quote+contents[i]+quote);
        val token = scanner.next();
        test.check(test.string,"raw token","STRING",token.kind);
        test.check(test.string,"raw contents",contents[i],token.text);
        test.check(test.string,"raw EOF","EOF",scanner.next().kind);
        test.check(test.string,"raw scanner error","",scanner.error);
    }
    val backslash = lexer.lexer(quote+"text\\"+quote+";");
    test.check(test.string,"backslash does not escape raw delimiter","text\\",backslash.next().text);
    test.check(test.string,"delimiter leaves following token",";",backslash.next().kind);
    val incomplete = parser.parse("# first line\nval s = "+quote+"content\nmore");
    test.check_contains("raw diagnostic","Unterminated raw string",incomplete.error);
    test.check(test.int,"raw error opening line",2,incomplete.line);
    test.check(test.int,"raw error opening column",9,incomplete.column);

    val literals = ["1_000","0XfF","0b10__10","0B1010_0101","00012","0x0","4__2"];
    val decimals = ["1000","255","10","165","00012","0","42"];
    for (i in 0:literals.length()) {
        val scanner = lexer.lexer(literals[i]); val token = scanner.next();
        test.check(test.string,"integer token","INT",token.kind);
        test.check(test.string,"integer spelling",decimals[i],token.text);
        test.check(test.string,"integer scanner error","",scanner.error);
    }
    val invalid = ["0x","0b","0b102","0x_FF","1_","0xFF_","0b_1","0xG","1_0.0","1.0_0","0x4000000000000000","4611686018427387904"];
    for (i in 0:invalid.length()) {
        val scanner = lexer.lexer(invalid[i]); scanner.next();
        test.check_true("invalid numeric literal: "+invalid[i],scanner.error != "");
    }

    val parsed = parser.parse("val result=1+2 if true else 3 if false else 4;");
    test.check(test.string,"conditional syntax","",parsed.error);
    val binding = parsed.nodes[parsed.nodes[parsed.root].children[0]];
    val conditional = parsed.nodes[parsed.nodes[binding.children[2]].children[0]];
    test.check(test.string,"conditional AST tag","EConditional",conditional.tag);
    test.check(test.string,"condition first","true",parsed.nodes[conditional.children[0]].text);
    test.check(test.string,"arithmetic inside true branch","EBinOp",parsed.nodes[conditional.children[1]].tag);
    test.check(test.string,"right associativity","EConditional",parsed.nodes[conditional.children[2]].tag);
    test.check_contains("conditional JSON","EConditional",parser.to_json(parsed));
    val checked = checker.check(parsed);
    test.check(test.string,"conditional check","",checked.error);
    test.check(test.int,"conditional expression type",1,checked.expression_types[parsed.nodes[binding.children[2]].children[0]]);
    val alias = checker.check(parser.parse("type Count=Int; val result:Count=1 if true else 2;"));
    test.check(test.string,"conditional type alias","",alias.error);
    val contextual = checker.check(parser.parse("val f:Int->Int=($x => x+1) if true else ($y => y+2);"));
    test.check(test.string,"conditional lambda context","",contextual.error);
    val branches = checker.check(parser.parse("val x=1 if true else \"wrong\";"));
    test.check_contains("branch mismatch","Conditional branches",branches.error);
    val condition = checker.check(parser.parse("val x=1 if 2 else 3;"));
    test.check_contains("condition type","Bool condition",condition.error);
    test.check_true("else is mandatory",parser.parse("val x=1 if true;").error != "");
    test.check_true("nested condition needs grouping",parser.parse("val x=1 if true if false else true else 2;").error != "");

    val with_comma = parser.parse("val a=[1,2,]; val b=(1,2,); val c=(42,);");
    val without_comma = parser.parse("val a=[1,2]; val b=(1,2); val c=(42,);");
    test.check(test.string,"trailing comma syntax","",with_comma.error);
    test.check(test.string,"trailing comma AST",parser.to_json(without_comma),parser.to_json(with_comma));
    val assignments = parser.parse("x+=rhs(); receiver().value+=rhs(); array()[index()]+=rhs(); x=x+1; receiver().value=1; array()[index()]=1;");
    test.check(test.string,"assignment syntax","",assignments.error);
    val statements = assignments.nodes[assignments.root].children;
    val targets = ["EVar","EFieldAccess","ESubscript"];
    val plain = ["SAssign","SFieldAssign","SSubscriptAssign"];
    for (i in 0:3) {
        val stmt = assignments.nodes[statements[i]];
        test.check(test.string,"compound node","SCompoundAssign",stmt.tag);
        test.check(test.string,"compound operation","Add",stmt.text);
        test.check(test.int,"target and RHS only",2,stmt.children.length());
        test.check(test.string,"compound target",targets[i],assignments.nodes[stmt.children[0]].tag);
        test.check(test.string,"RHS is not expanded","ECall",assignments.nodes[stmt.children[1]].tag);
        test.check(test.string,"plain assignment preserved",plain[i],assignments.nodes[statements[i+3]].tag);
    }
    test.check_contains("compound JSON","SCompoundAssign",parser.to_json(assignments));
    val compound = checker.check(parser.parse("record Box { var value:Int } var x=1; val b=Box(2); val a=[3]; x+=1; b.value+=2; a[0]+=3;"));
    test.check(test.string,"compound checking","",compound.error);
    io.write_all("Checked lexical and expression specification regressions\n");
}
def driver_calls() : Unit {
    val source = """
def grouped(a:Int,b:Int):Int { return a+b; }
def curried(a:Int):Int->Int { return $b:Int => a+b; }
val alias:Int->Int->Int=curried; val partial=alias(40);
val first=curried(40,2); val second=grouped(40)(2);
def factory():Int->Int { return $x:Int => x; }
val thunk=factory; val returned=thunk();
record Box { value:Int }
implement Box { def make(self:Self,a:Int):Int->Int { return $b:Int => self.value+a+b; } }
val method:Int->Int->Int=Box(10).make; val third=method(20,12);
val nested:Int->Int->Int=$x:Int => $y => x+y;
""";
    val parsed=parser.parse(source); test.check(test.string,"call syntax","",parsed.error);
    val result=checker.check(parsed); test.check(test.string,"call checking","",result.error);
    val names=["first","second","third"];
    for (i in 0:names.length()) { test.check(test.int,"applied result",1,result.globals.items[result.globals.find(names[i])].typ); }
    val partial=result.types.items[result.globals.items[result.globals.find("partial")].typ];
    test.check(test.string,"partial type","Func",partial.tag); test.check(test.int,"partial input count",2,partial.children.length());
    val thunk=result.types.items[result.globals.items[result.globals.find("thunk")].typ];
    test.check(test.int,"zero-argument boundary",1,thunk.children.length());
    test.check(test.string,"thunk returns a function","Func",result.types.items[thunk.children[0]].tag);
    val errors=["def f():Int->Int { return $x:Int => x; } f(1);","def f(x:Int):Int { return x; } f();","def f(x:Int):Int { return x; } f(1,2);"];
    for (i in 0:errors.length()) { test.check_true("call rejection",checker.check(parser.parse(errors[i])).error!=""); }
    io.write_all("Checked successive application types and explicit empty-call boundaries\n");
}
val driver_request = support.Request(process.arguments(),0,""); driver_request.field();
val driver_mode = driver_request.field(); val driver_path = driver_request.field();
val driver_data = support.Request(fs.read_text(driver_path),0,"");
if (driver_mode == "checker") { driver_semantic(driver_data); }
else { if (driver_mode == "parser") { driver_syntax(driver_data); }
else { if (driver_mode == "linker") { driver_link(driver_data); }
else { if (driver_mode == "spec") { driver_spec(); driver_calls(); } else { test.fail("unknown frontend driver mode"); } } } }
test.check(test.string,"fixture frame", "",driver_data.error);
