import std.test as test;
import test_support.compiler as compiler;
import std.fs as fs;
import std.process as process;
import std.string as str;
import std.binary as binary;

val prelude="import std.autodiff as ad;\nfrom std.tensor import F32,F64,I64,BOOL,DType,from_array,zeros,ones,full,reshape,assert_shape,linear,sigmoid,argmax;\n";
def run(label:String,source:String,expected:String):Unit { compiler.check_stdout(label,prelude+source,expected); }
def reject(label:String,source:String,message:String):Unit { compiler.check_error(label,prelude+source,message); }
def runtime_error(label:String,source:String,message:String):Unit {
    val result=compiler.run_source(prelude+source);
    test.check_true(label+" fails",result.status!=0);test.check_contains(label,message,result.stderr);
}
def accumulation(u:Unit):Unit {
    run("reused operands, aliases, disconnected roots and independent snapshots","""
val x=from_array[F64,2,2]([1.0,2.0,3.0,4.0]);val alias=x;val z=ones[F64,3]();
def objective(tape:ad.Tape):Tensor[F64] {ad.watch(tape,x);ad.watch(tape,alias);ad.watch(tape,z);return x.matmul(x).sum();}
val pass=ad.record(objective);print(pass.value.get());ad.backward(pass);
val gradient:Tensor[F64,2,2]=ad.grad(pass,x);print(gradient.to_array());
print(ad.has_grad(pass,x));print(ad.has_grad(pass,z));print(ad.grad(pass,z).to_array());
gradient.set(0,0,999.0);print(ad.grad(pass,x).get(0,0));ad.close(pass);ad.close(pass);print(gradient.get(0,0));
val scalar=full[F64](3.0);val disconnected=ones[F64,2]();
def identity(tape:ad.Tape):Tensor[F64] {ad.watch(tape,disconnected);ad.watch(tape,scalar);return scalar;}
val direct=ad.record(identity);ad.backward(direct);print(ad.grad(direct,scalar).get());print(ad.grad(direct,disconnected).to_array());
""","54.0\n[7.0, 11.0, 9.0, 13.0]\ntrue\nfalse\n[0.0, 0.0, 0.0]\n7.0\n999.0\n1.0\n[0.0, 0.0]\n");
}
def seeds_and_types(u:Unit):Unit {
    run("declared dtype and shape inference through function values and partial application","""
val x=ones[F32,2,3]();val bias=zeros[F32,3]();
def objective(t:ad.Tape):Tensor[F32,2,3] {ad.watch(t,x);ad.watch(t,bias);return x+bias;}
val recorder:(ad.Tape->Tensor[F32,2,3])->ad.Recording[Tensor[F32,2,3]]=ad.record;
val pass=recorder(objective);val seed=from_array[F32,2,3]([1.0f,2.0f,3.0f,4.0f,5.0f,6.0f]);
val backward=ad.backward_with(pass);backward(seed);
val gradient:ad.Recording[Tensor[F32,2,3]]->Tensor[F32,3]->Tensor[F32,3]=ad.grad;
val dx:Tensor[F32,2,3]=ad.grad(pass,x);print(dx.to_array());print(gradient(pass,bias).to_array());val dtype:DType=F32();print(dx.dtype()==dtype);
""","[1.0, 2.0, 3.0, 4.0, 5.0, 6.0]\n[5.0, 7.0, 9.0]\ntrue\n");
    reject("integer watch bound","def f(t:ad.Tape):Unit {ad.watch(t,ones[I64,2]());}","violates bound");
    reject("boolean detach bound","ad.stop_gradient(ones[BOOL,2]());","violates bound");
    reject("scalar-only default backward","def f(p:ad.Recording[Tensor[F64,2]]):Unit {ad.backward(p);}","rank mismatch");
    reject("gradient shape from parameter","def f(p:ad.Recording[Tensor[F64]],x:Tensor[F32,2]):Tensor[F32,3] {return ad.grad(p,x);}","Return type mismatch");
    reject("incompatible seed dtype","def f(p:ad.Recording[Tensor[F64,2]]):Unit {ad.backward_with(p,ones[F32,2]());}","Type mismatch");
}
def views_and_detach(u:Unit):Unit {
    run("logical view adjoints, repeated gather and explicit stop_gradient","""
val x=from_array[F64,2,3]([1.0,2.0,3.0,4.0,5.0,6.0]);val indices=[2,0,2];
def objective(t:ad.Tape):Tensor[F64] {
 ad.watch(t,x);val transposed=x.transpose();val copy=transposed.clone();
 val shaped=reshape[F64,3,2](copy);val exact=assert_shape[F64,3,2](shaped);
 return exact.gather_rows(indices).sum();
}
val pass=ad.record(objective);indices[0]=1;ad.backward(pass);print(ad.grad(pass,x).to_array());
def sliced(t:ad.Tape):Tensor[F64] {ad.watch(t,x);return x.slice_rows(1,1).sum_rows().mean();}
val rows=ad.record(sliced);ad.backward(rows);print(ad.grad(rows,x).to_array());
def detached(t:ad.Tape):Tensor[F64] {ad.watch(t,x);return (x+ad.stop_gradient(x)).sum();}
val stop=ad.record(detached);ad.backward(stop);print(ad.grad(stop,x).to_array());
val empty=zeros[F64,0,3]();
def nothing(t:ad.Tape):Tensor[F64] {ad.watch(t,empty);return empty.sum();}
val zero=ad.record(nothing);ad.backward(zero);print(zero.value.get());print(ad.has_grad(zero,empty));print(ad.grad(zero,empty).shape());
""","[1.0, 0.0, 2.0, 1.0, 0.0, 2.0]\n[0.0, 0.0, 0.0, 0.333333333333333, 0.333333333333333, 0.333333333333333]\n[1.0, 1.0, 1.0, 1.0, 1.0, 1.0]\n0.0\ntrue\n[0, 3]\n");
}
def loss_and_composition(u:Unit):Unit {
    run("F32 parameters with F64 loss and immutable label snapshots","""
val x=ones[F32,2,3]();val labels=[0,1];
def objective(t:ad.Tape):Tensor[F64] {ad.watch(t,x);return x.cross_entropy_tensor(labels);}
val pass=ad.record(objective);labels[0]=2;ad.backward(pass);
val g:Tensor[F32,2,3]=ad.grad(pass,x);val double:DType=F64();val single:DType=F32();print(pass.value.dtype()==double);print(g.dtype()==single);
print(g.get(0,0)<0.0f);print(g.get(0,2)>0.0f);print(g.get(1,1)<0.0f);
val w=zeros[F64,3,2]();val b=zeros[F64,2]();val features=ones[F64,4,3]();
def forward(t:ad.Tape):Tensor[F64] {ad.watch(t,w);ad.watch(t,b);return (features |> linear(w,b) |> sigmoid).mean();}
val f=ad.record(forward);ad.backward(f);print(ad.grad(f,w).to_array());print(ad.grad(f,b).to_array());
""","true\ntrue\ntrue\ntrue\ntrue\n[0.125, 0.125, 0.125, 0.125, 0.125, 0.125]\n[0.125, 0.125]\n");
}
def invalid_lifecycle(u:Unit):Unit {
    val base="val x=ones[F64,2]();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);return x.sum();}val p=ad.record(f);";
    runtime_error("gradient before backward",base+"ad.grad(p,x);","successful backward");
    runtime_error("double backward",base+"ad.backward(p);ad.backward(p);","only once");
    runtime_error("closed recording",base+"ad.close(p);ad.backward(p);","only once");
    runtime_error("unwatched identity",base+"ad.backward(p);ad.grad(p,x.clone());","watched by this Recording");
    runtime_error("modified watched Tensor",base+"x.set(0,2.0);ad.backward(p);","modified in place");
    runtime_error("modified through alias",base+"val view=reshape[F64,1,2](x);view.set(0,0,2.0);ad.backward(p);","modified in place");
    runtime_error("escaped Tape","""
val x=ones[F64,2]();var escaped:ad.Tape->Unit=$t:ad.Tape=>unit;
def f(t:ad.Tape):Tensor[F64] {escaped=$u:ad.Tape=>ad.watch(t,x);ad.watch(t,x);return x.sum();}
val p=ad.record(f);def use(t:ad.Tape):Tensor[F64] {escaped(t);ad.watch(t,x);return x.sum();}ad.record(use);
""","only valid inside");
    runtime_error("nested recording","""
val x=ones[F64,2]();def inner(t:ad.Tape):Tensor[F64] {ad.watch(t,x);return x.sum();}
def outer(t:ad.Tape):Tensor[F64] {ad.watch(t,x);val p=ad.record(inner);return x.sum();}ad.record(outer);
""","nested autodiff");
    runtime_error("wrong dynamic seed shape","""
val x=ones[F64,2]();def f(t:ad.Tape):Tensor[F64,_] {ad.watch(t,x);return x;}
val p=ad.record(f);val seed:Tensor[F64,_]=ones[F64,3]();ad.backward_with(p,seed);
""","seed dtype or shape mismatch");
}
def invalid_operations(u:Unit):Unit {
    runtime_error("extracting scalar breaks graph","val x=ones[F64,2]();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);print(x.get(0));return x.sum();}ad.record(f);","no autodiff rule");
    runtime_error("extracting array breaks graph","val x=ones[F64,2]();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);x.to_array();return x.sum();}ad.record(f);","no autodiff rule");
    runtime_error("unknown extern derivative","val x=ones[F64,2]();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);argmax(x);return x.sum();}ad.record(f);","no autodiff rule");
    runtime_error("write while recording","val x=ones[F64,2]();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);x.set(0,2.0);return x.sum();}ad.record(f);","in-place modification");
    runtime_error("watch after operation","val x=ones[F64,2]();val y=ones[F64,2]();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);val z=x.sum();ad.watch(t,y);return z;}ad.record(f);","watch must precede");
    runtime_error("preexisting alias","val x=ones[F64,2,2]();val y=x.transpose();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);return y.sum();}ad.record(f);","view created outside");
    runtime_error("shared watched storage","val x=ones[F64,2]();val y=reshape[F64,2](x);def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);ad.watch(t,y);return x.sum();}ad.record(f);","must not share storage");
    runtime_error("saved constant modified","val x=ones[F64,2,2]();val w=ones[F64,2,2]();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,w);return x.matmul(w).sum();}val p=ad.record(f);x.set(0,0,2.0);ad.backward(p);","modified in place");
    runtime_error("saved activation modified","val x=ones[F64,2]();var y=zeros[F64,2]();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);y=x.sigmoid();return y.sum();}val p=ad.record(f);y.set(0,0.0);ad.backward(p);","modified in place");
    runtime_error("unrelated output","val x=ones[F64,2]();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);return full[F64](1.0);}ad.record(f);","not connected");
    runtime_error("source cannot construct Tape","val fake=ad.Tape();","created only by record");
}
def moving_gc(u:Unit):Unit {
    val directory=test.temp_dir()+"/ad-gc";fs.create_directories(directory);
    fs.write_text(directory+"/main.ms",prelude+"""
var total=0.0;
for (iteration in 0:120) {
 val x=ones[F64,4,4]();val unused=zeros[F64,4]();
 def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);ad.watch(t,unused);return (x.matmul(x)+x).sum();}
 val pass=ad.record(f);ad.backward(pass);val g=ad.grad(pass,x);total+=g.get(0,0);
 if (iteration%2==0) {ad.close(pass);}val pressure=zeros[F64,128]();
}
print(total);
""");
    val artifact=directory+"/main.mlgb";
    val compiled=compiler.invoke(["--write-bytecode",artifact,directory+"/main.ms"],directory,new Array[String](0));
    test.check(test.int,"compile AD GC pressure: "+compiled.stderr,0,compiled.status);
    val bytes=fs.read_text(artifact);
    # test_support.compiler deliberately invokes the frozen bootstrap compiler.
    test.check(test.int,"frozen AD bytecode minor version",2,str.byte_at(bytes,6));
    val decoded=process.capture([process.environment("MULANG_HOME")+"/build/vm/bcdump",artifact],directory,new Array[String](0));
    test.check(test.int,"decode AD program and imported library instructions: "+decoded.stderr,0,decoded.status);
    test.check_contains("AD disassembly","AUTODIFF",decoded.stdout);
    val future=directory+"/future.mlgb";
    # MLBC 1.5 is supported and requires public type metadata. 1.6 is unknown.
    fs.write_text(future,str.substring(bytes,0,6)+binary.byte(6)+str.substring(bytes,7,str.length(bytes)-7));
    val unsupported=process.capture([process.executable(),future],directory,["MULANG_VM_QUIET","1"]);
    test.check_true("future bytecode rejected",unsupported.status!=0);
    test.check_contains("future bytecode version diagnostic","Unsupported bytecode version",unsupported.stderr);
    val missing=directory+"/missing-types.mlgb";
    fs.write_text(missing,str.substring(bytes,0,6)+binary.byte(5)+str.substring(bytes,7,str.length(bytes)-7));
    val incomplete=process.capture([process.executable(),missing],directory,["MULANG_VM_QUIET","1"]);
    test.check_true("1.5 without public types rejected",incomplete.status!=0);
    test.check_contains("missing public types diagnostic","Invalid type metadata: missing public type sections",incomplete.stderr);

    # The active C++ frontend emits 1.5 even when the program uses only older ops.
    val native_artifact=directory+"/cpp.mlgb";
    val home=process.environment("MULANG_HOME");
    val native=process.capture([home+"/build/vm/frontend/mulang-frontend","--root",home,"--root",home+"/stdlib","--write-bytecode",native_artifact,directory+"/main.ms"],directory,["MULANG_VM_QUIET","1"]);
    test.check(test.int,"compile C++ AD GC pressure: "+native.stderr,0,native.status);
    test.check(test.int,"C++ public type bytecode minor version",5,str.byte_at(fs.read_text(native_artifact),6));
    for (program in [artifact,native_artifact]) {
        for (workers in 1:5) { if (workers!=3) {
            val result=process.capture([process.executable(),program],directory,["MULANG_VM_QUIET","1","MULANG_GC_STRESS","1","MULANG_GC_WORKERS","%d"%(workers,),"MULANG_GC_EDEN_BYTES","65536","MULANG_GC_SURVIVOR_BYTES","65536","MULANG_GC_OLD_MAX_BYTES","16777216","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""]);
            test.check(test.int,"AD moving GC "+program+": "+result.stderr,0,result.status);test.check(test.string,"AD moving GC result","1080.0\n",result.stdout);
        } }
        val limited=process.capture([process.executable(),program],directory,["MULANG_VM_QUIET","1","MULANG_AD_MAX_NODES","1","MULANG_TEST_CASE","","MULANG_TEST_REPORT",""]);
        test.check_true("graph budget enforced",limited.status!=0);test.check_contains("graph budget diagnostic","node limit",limited.stderr);
    }
}
def tasks(u:Unit):Unit {
    runtime_error("pending graph Tensor cannot cross tasks","""
import std.task as task;
val x=ones[F64,2]();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);return x.sum();}val p=ad.record(f);
def child(ctx:task.Context[Int, Unit], value:Tensor[F64,2]):Unit {print(value.get(0));}task.spawn(child,x);
""","live autodiff graph");
    run("task-local recordings and independent detached copies","""
import std.task as task;
def child(ctx:task.Context[Int, Unit], value:Tensor[F64,2]):Unit {
 def f(t:ad.Tape):Tensor[F64] {ad.watch(t,value);return (value+value).sum();}
 val p=ad.record(f);ad.backward(p);print(ad.grad(p,value).to_array());ad.close(p);
}
val x=ones[F64,2]();def f(t:ad.Tape):Tensor[F64] {ad.watch(t,x);return x.sum();}val p=ad.record(f);
val worker=task.spawn(child,ad.stop_gradient(x).clone());print(task.join(worker));ad.backward(p);print(ad.grad(p,x).to_array());
""","[2.0, 2.0]\n0\n[1.0, 1.0]\n");
}
test.run("autodiff",[test.group("reverse mode",[test.test_case("accumulation",accumulation),test.test_case("seeds and static types",seeds_and_types),test.test_case("views and detach",views_and_detach),test.test_case("loss and composition",loss_and_composition),test.test_case("invalid lifecycle",invalid_lifecycle),test.test_case("invalid operations",invalid_operations),test.test_case("moving GC and graph budgets",moving_gc),test.test_case("task isolation",tasks)])]);
