import std.test as test;
import std.tensor as tensor;
import std.tensor.resident as resident;
import std.process as process;
import qwen.cache as cache;
from std.tensor import F32;

def management(u:Unit):Unit {
    var device=process.environment("MULANG_RESIDENT_TEST_DEVICE");if(device=="") {device="cpu";}
    val model=resident.persistent(tensor.device(device));val frame=resident.open(model.device);
    val history=cache.create(model,2,4);
    val key=resident.upload(frame,tensor.ones[F32,2,8,128]());
    val value=resident.upload(frame,tensor.full[F32,2,8,128](2.0f));
    cache.append(history,0,key,value);
    test.check(test.float(0.0f),"layers own separate buffers",0.0f,resident.to_host(history.keys[1]).get(0,0,0));
    cache.append(history,1,key,value);cache.advance(history,2);
    test.check(test.int,"Mulang advances position",2,history.position);
    test.check(test.float(0.0f),"new keys copied",1.0f,resident.to_host(history.keys[0]).get(1,7,127));
    resident.close(frame);
    # Reset changes the valid prefix; the next append overwrites that prefix.
    cache.reset(history);val next=resident.open(model.device);
    val newkey=resident.upload(next,tensor.full[F32,1,8,128](7.0f));
    val newvalue=resident.upload(next,tensor.full[F32,1,8,128](3.0f));
    cache.append(history,0,newkey,newvalue);cache.advance(history,1);
    test.check(test.int,"reset and advance",1,history.position);
    val query=resident.zeros[1,16,128](next,[1,16,128]);
    val output=query |> resident.attention(history.keys[0],history.values[0],history.position,true);
    test.check(test.float(0.00001f),"attention ignores stale rows",3.0f,resident.to_host(output).get(0,15,127));
    resident.close(next);resident.close(model);
}
test.run("qwen cache",[test.group("Mulang policy",[test.test_case("append, per-layer isolation, reset and valid prefix",management)])]);
