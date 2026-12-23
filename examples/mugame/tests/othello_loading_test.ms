import othello.network as network;
import othello.board as board;
import std.tensor as tensor;
import std.tensor.resident as resident;
import std.fs as fs;
import std.process as process;
import std.test as test;

def cached_weights():network.Weights {
    var path=process.environment("OTHELLO_MODEL");
    if(path=="") { path=process.environment("MULANG_HOME")+"/build/othello/alphazero.pt"; }
    if(not fs.exists(path)) { test.skip("import the Othello checkpoint to test cached model loading"); }
    val temporary=test.temp_dir()+"/weights.pt";
    fs.write_text(temporary,fs.read_text(path));
    val job=tensor.load_bg(temporary);
    while(tensor.load_poll(job)==0) { }
    test.check(test.int,"background checkpoint ready",1,tensor.load_poll(job));
    val state=tensor.load_result(job);
    process.remove_file(temporary);
    return network.weights_from_state(state);
}

def reuse_cpu(ignored:Unit):Unit {
    val weights=cached_weights();
    val first=network.prepare_on(tensor.cpu(),weights);
    val expected=network.predict(first,board.create());
    network.release(first);
    # The checkpoint is gone and the first model has been released. Only the
    # shared host weights remain available to prepare another inference model.
    val second=network.prepare_on(tensor.cpu(),weights);
    val actual=network.predict(second,board.create());
    network.release(second);
    test.check(test.int,"policy length",65,actual.policy.length());
    for(i in 0:65) {
        test.check(test.double(0.0),"cached CPU policy",expected.policy[i],actual.policy[i]);
    }
    test.check(test.double(0.0),"cached CPU value",expected.value,actual.value);
}

def reuse_gpu(ignored:Unit):Unit {
    val probe=resident.persistent(tensor.auto_device());
    val device=probe.device;
    resident.close(probe);
    if(device.kind!=2) { test.skip("compatible MUSA/muDNN backend unavailable"); }
    val weights=cached_weights();
    val gpu=network.prepare_on(device,weights);
    val expected=network.predict(gpu,board.create());
    network.release(gpu);
    val cpu=network.prepare_on(tensor.cpu(),weights);
    val actual=network.predict(cpu,board.create());
    network.release(cpu);
    for(i in 0:65) {
        test.check(test.double(0.0001),"GPU / CPU cached policy",expected.policy[i],actual.policy[i]);
    }
    test.check(test.double(0.0001),"GPU / CPU cached value",expected.value,actual.value);
}

test.run("othello loading",[test.group("cached weights",[
    test.test_case("CPU model recreation without checkpoint",reuse_cpu),
    test.test_case("GPU to CPU without checkpoint",reuse_gpu)
])]);
