import std.fs as fs;
import std.process as process;
import std.tensor as tensor;
import std.test as test;
import test_support.compiler as compiler;
from std.tensor import F32,F64,I64,BOOL,zeros,ones,from_array;

def state_round_trip(u:Unit):Unit {
    val weight=from_array[F64,2,3]([1.0,2.0,3.0,4.0,5.0,6.0]);
    val count=from_array[I64,2]([9007199254740993,9007199254740995]);
    val flag=from_array[BOOL,2]([true,false]);val empty=zeros[F32,0,3]();
    val state=tensor.state_dict([tensor.parameter("layer.weight",weight.transpose()),
        tensor.parameter("count",count),tensor.parameter("flag",flag),tensor.parameter("empty",empty)]);
    weight.set(0,0,7.0);
    val path=test.temp_dir()+"/weights.pt";tensor.save(state,path);
    val loaded=tensor.load(path);
    test.check(test.int,"named tensor count",4,loaded.entries.length());
    test.check(test.string,"keys preserve names","layer.weight",loaded.entries[0].name);
    val target=zeros[F32,2,3]();val alias=target;val count_target=zeros[I64,2]();val flag_target=zeros[BOOL,2]();
    tensor.load_state_dict([tensor.parameter("layer.weight",target.transpose()),
        tensor.parameter("count",count_target),tensor.parameter("flag",flag_target),tensor.parameter("empty",zeros[F32,0,3]())],loaded);
    test.check(test.array(test.float(0.0f)),"live state, transposed layout and float conversion",[7.0f,2.0f,3.0f,4.0f,5.0f,6.0f],alias.to_array());
    test.check(test.array(test.int),"I64 values are exact",count.to_array(),count_target.to_array());
    test.check(test.array(test.bool),"BOOL values preserved",flag.to_array(),flag_target.to_array());
    tensor.save(loaded,path);
    val again=zeros[F64,2,3]();
    tensor.load_state_dict([tensor.parameter("layer.weight",again.transpose()),tensor.parameter("count",count_target),
        tensor.parameter("flag",flag_target),tensor.parameter("empty",empty)],tensor.load(path));
    test.check(test.array(test.double(0.0)),"loaded state can be saved again",weight.to_array(),again.to_array());
}
def strict_loading(u:Unit):Unit {
    val setup="import std.tensor as tensor;from std.tensor import F64,I64,BOOL,zeros;\n";
    val bodies=[
        "tensor.state_dict([tensor.parameter(\"x\",zeros[F64,2]()),tensor.parameter(\"x\",zeros[F64,2]())]);",
        "tensor.load_state_dict([tensor.parameter(\"x\",zeros[F64,2]())],tensor.state_dict([tensor.parameter(\"other\",zeros[F64,2]())]));",
        "tensor.load_state_dict([tensor.parameter(\"x\",zeros[F64,2]()),tensor.parameter(\"y\",zeros[F64,2]())],tensor.state_dict([tensor.parameter(\"x\",zeros[F64,2]())]));",
        "tensor.load_state_dict([tensor.parameter(\"x\",zeros[F64,2]())],tensor.state_dict([tensor.parameter(\"x\",zeros[F64,3]())]));",
        "tensor.load_state_dict([tensor.parameter(\"x\",zeros[F64,2]())],tensor.state_dict([tensor.parameter(\"x\",zeros[F64,1,2]())]));",
        "tensor.load_state_dict([tensor.parameter(\"x\",zeros[I64,2]())],tensor.state_dict([tensor.parameter(\"x\",zeros[BOOL,2]())]));"
    ];
    val messages=["duplicate key","unexpected key","missing key","shape mismatch","rank mismatch","dtype mismatch"];
    for (i in 0:bodies.length()) {
        val result=compiler.run_source(setup+bodies[i]);
        test.check_true("invalid state rejected",result.status!=0);
        test.check_contains("state diagnostic",messages[i],result.stderr);
    }
}
def moving_gc(u:Unit):Unit {
    val directory=test.temp_dir()+"/gc";fs.create_directories(directory);
    fs.write_text(directory+"/main.ms","""
import std.tensor as tensor;
import std.process as process;
from std.tensor import F64,zeros;
val source=zeros[F64,2,3]();val target=zeros[F64,2,3]();val alias=target;
val state=tensor.state_dict([tensor.parameter("weight",source.transpose())]);
for (i in 0:10) {
    source.set(0,0,cvtDouble(i));tensor.save(state,"weights.pt");
    tensor.load_state_dict([tensor.parameter("weight",target.transpose())],tensor.load("weights.pt"));
    if (alias.get(0,0)!=cvtDouble(i)) { process.exit(1); }
}
print(alias.get(0,0));
""");
    val artifact=directory+"/main.mlgb";
    val compiled=compiler.invoke(["--write-bytecode",artifact,directory+"/main.ms"],directory,new Array[String](0));
    test.check(test.int,"compile serialization GC: "+compiled.stderr,0,compiled.status);
    for (workers in 1:5) {
        if (workers!=3) {
            val result=process.capture([process.executable(),artifact],directory,["MULANG_VM_QUIET","1","MULANG_GC_STRESS","1","MULANG_GC_WORKERS","%d"%(workers,),"MULANG_GC_EDEN_BYTES","65536","MULANG_GC_SURVIVOR_BYTES","65536","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""]);
            test.check(test.int,"serialization survives moving GC: "+result.stderr,0,result.status);
            test.check(test.string,"serialization GC values","9.0\n",result.stdout);
        }
    }
}
test.run("serialization",[test.group("state_dict",[test.test_case("round trip",state_round_trip),
    test.test_case("strict loading",strict_loading),test.test_case("moving GC",moving_gc)])]);
