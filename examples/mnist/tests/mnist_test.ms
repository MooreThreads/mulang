import std.fs as fs;
import std.math as math;
import std.process as process;
import std.random as random;
import std.tensor as tensor;
import std.string as str;
import std.test as test;
import digits.app as app;
import digits.data as data;
import digits.model as model;
import digits.util as util;
from std.tensor import F64, zeros, from_array;

def csv_row(label : Int, pixel : Int) : String {
    var text = "%d" % (label,);
    for (i in 0:784) { text = text + ",%d" % (pixel,); }
    return text;
}
def normalization(u : Unit) : Unit {
    val pixels = new Array[Int](784,255); val values = data.normalize(pixels);
    test.check(test.int,"all pixels preserved",784,values.length());
    for (i in 0:784) { test.check(test.double(0.0),"normalization",1.0,values[i]); }
    pixels[0]=0; pixels[31]=128; pixels[783]=64;
    val normalized=data.normalize(pixels);
    test.check(test.double(0.0),"first pixel",0.0,normalized[0]);
    test.check(test.double(1.0e-15),"individual pixel",128.0/255.0,normalized[31]);
    test.check(test.double(1.0e-15),"last pixel",64.0/255.0,normalized[783]);
}
def csv_loading(u : Unit) : Unit {
    val path=test.temp_dir()+"/digits.csv";
    fs.write_text(path,csv_row(5,255)+"\r\n"+csv_row(7,0));
    val dataset=data.load(path,10);
    test.check(test.int,"actual rows",2,dataset.count);
    test.check(test.array(test.int),"labels",[5,7],dataset.labels);
    test.check(test.array(test.int),"unpooled Tensor shape",[2,784],dataset.features.shape());
    test.check(test.double(0.0),"first image",1.0,dataset.features.get(0,783));
    test.check(test.double(0.0),"second image",0.0,dataset.features.get(1,0));
    test.check(test.array(test.double(0.0)),"single input row",new Array[Double](784,1.0),data.input(dataset,0));
    test.check(test.int,"sample limit",1,data.load(path,1).count);
    val image=data.image(path,1);
    test.check(test.int,"indexed label",7,image.label);
    test.check(test.int,"ASCII preview",28*29,str.length(data.render(image.pixels)));
}
def csv_blocks(u : Unit) : Unit {
    val path=test.temp_dir()+"/blocks.csv"; val first=csv_row(1,0)+"\n"; var text="";
    for (i in 0:170) { text=text+first; }
    fs.write_text(path,text+csv_row(9,255));
    val dataset=data.load(path,1000);
    test.check(test.int,"CSV block boundary",171,dataset.count);
    test.check(test.double(0.0),"last pixel after block boundary",1.0,dataset.features.get(170,783));
    test.check(test.int,"indexed row across blocks",9,data.image(path,170).label);
}
def stable_softmax(u : Unit) : Unit {
    val classifier=model.create(42);
    classifier.output_weights.fill_uniform(42,0.0,0.0);
    classifier.output_bias.fill_uniform(42,1000.0,1000.0);
    classifier.output_bias.set(3,1001.0);
    val prediction=model.predict(classifier,new Array[Double](784,0.0),2);
    test.check(test.int,"argmax",3,prediction.digit); var sum=0.0;
    for (i in 0:10) {
        test.check_true("finite probability",math.isfinite(prediction.probabilities[i])); sum+=prediction.probabilities[i];
    }
    test.check(test.double(1.0e-12),"probability sum",1.0,sum);
    classifier.output_bias.set(2,-1000.0);
    test.check_true("unlikely class has finite loss",math.isfinite(model.predict(classifier,new Array[Double](784,0.0),2).loss));
    classifier.output_bias.fill_uniform(42,0.0,0.0);
    test.check(test.int,"first class wins tied logits",0,model.predict(classifier,new Array[Double](784,0.0),0).digit);
    classifier.output_bias.set(7,1.0e-17);
    val close=model.predict(classifier,new Array[Double](784,0.0),7);
    test.check(test.double(0.0),"softmax can round distinct logits to equal probabilities",close.probabilities[0],close.probabilities[7]);
    test.check(test.int,"class selection uses logits before rounding",7,close.digit);
}
def objective(classifier:model.Classifier, inputs:Tensor[F64,_,784], labels:Array[Int]):Double {
    return model.forward(classifier,inputs).cross_entropy(labels);
}
def gradients(u:Unit):Unit {
    val classifier=model.create(42); val state=model.optimizer();
    val inputs=zeros[F64,2,784](); inputs.set(0,0,0.7); inputs.set(1,0,0.25); inputs.set(1,8,0.6);
    val labels=[1,3]; val step=1.0e-5;
    val original=[classifier.input_weights.get(0,0),classifier.hidden_bias.get(0),classifier.output_weights.get(0,1),classifier.output_bias.get(1)];
    val expected=new Array[Double](4,0.0);
    for (coordinate in 0:4) {
        if (coordinate==0) { classifier.input_weights.set(0,0,original[0]+step); }
        if (coordinate==1) { classifier.hidden_bias.set(0,original[1]+step); }
        if (coordinate==2) { classifier.output_weights.set(0,1,original[2]+step); }
        if (coordinate==3) { classifier.output_bias.set(1,original[3]+step); }
        val plus=objective(classifier,inputs,labels);
        if (coordinate==0) { classifier.input_weights.set(0,0,original[0]-step); }
        if (coordinate==1) { classifier.hidden_bias.set(0,original[1]-step); }
        if (coordinate==2) { classifier.output_weights.set(0,1,original[2]-step); }
        if (coordinate==3) { classifier.output_bias.set(1,original[3]-step); }
        val minus=objective(classifier,inputs,labels);
        expected[coordinate]=(plus-minus)/(2.0*step);
        if (coordinate==0) { classifier.input_weights.set(0,0,original[0]); }
        if (coordinate==1) { classifier.hidden_bias.set(0,original[1]); }
        if (coordinate==2) { classifier.output_weights.set(0,1,original[2]); }
        if (coordinate==3) { classifier.output_bias.set(1,original[3]); }
    }
    val before=objective(classifier,inputs,labels);
    model.learn_batch(classifier,state,inputs,labels,0.01);
    val after=[classifier.input_weights.get(0,0),classifier.hidden_bias.get(0),classifier.output_weights.get(0,1),classifier.output_bias.get(1)];
    for (i in 0:4) { test.check(test.double(1.0e-7),"gradient through both layers and biases",expected[i],(original[i]-after[i])/0.01); }
    test.check_true("SGD step lowers loss",objective(classifier,inputs,labels)<before);
}
# The former hand-written chain rule is retained only as a regression oracle.
def manual_step(classifier:model.Classifier,state:model.Optimizer,inputs:Tensor[F64,_,784],labels:Array[Int],rate:Double):Unit {
    val hidden=inputs |> tensor.linear(classifier.input_weights,classifier.hidden_bias) |> tensor.sigmoid;
    val logits=hidden |> tensor.linear(classifier.output_weights,classifier.output_bias);
    val output_gradient=logits.softmax_gradient(labels);
    val second_weights=hidden.transpose().matmul(output_gradient);
    val second_bias=output_gradient.sum_rows();
    val preactivation=hidden.sigmoid_backward(output_gradient.matmul(classifier.output_weights.transpose()));
    val first_weights=inputs.transpose().matmul(preactivation);val first_bias=preactivation.sum_rows();
    classifier.input_weights.sgd_step(first_weights,state.input_velocity,rate,0.9);
    classifier.hidden_bias.sgd_step(first_bias,state.hidden_velocity,rate,0.9);
    classifier.output_weights.sgd_step(second_weights,state.output_velocity,rate,0.9);
    classifier.output_bias.sgd_step(second_bias,state.bias_velocity,rate,0.9);
}
def autodiff_updates(u:Unit):Unit {
    val actual=model.create(42);val expected=model.create(42);
    val actual_state=model.optimizer();val expected_state=model.optimizer();
    val inputs=zeros[F64,2,784]();inputs.set(0,0,0.7);inputs.set(1,0,0.25);inputs.set(1,8,0.6);
    val labels=[1,3];
    for (step in 0:2) {
        model.learn_batch(actual,actual_state,inputs,labels,0.01);manual_step(expected,expected_state,inputs,labels,0.01);
        test.check(test.array(test.double(1.0e-12)),"AD input weights",expected.input_weights.to_array(),actual.input_weights.to_array());
        test.check(test.array(test.double(1.0e-12)),"AD hidden bias",expected.hidden_bias.to_array(),actual.hidden_bias.to_array());
        test.check(test.array(test.double(1.0e-12)),"AD output weights",expected.output_weights.to_array(),actual.output_weights.to_array());
        test.check(test.array(test.double(1.0e-12)),"AD output bias",expected.output_bias.to_array(),actual.output_bias.to_array());
        test.check(test.array(test.double(1.0e-12)),"AD input momentum",expected_state.input_velocity.to_array(),actual_state.input_velocity.to_array());
        test.check(test.array(test.double(1.0e-12)),"AD hidden momentum",expected_state.hidden_velocity.to_array(),actual_state.hidden_velocity.to_array());
        test.check(test.array(test.double(1.0e-12)),"AD output momentum",expected_state.output_velocity.to_array(),actual_state.output_velocity.to_array());
        test.check(test.array(test.double(1.0e-12)),"AD bias momentum",expected_state.bias_velocity.to_array(),actual_state.bias_velocity.to_array());
    }
}
def learning_and_model(u:Unit):Unit {
    # Synthetic class patterns check learning; they are not MNIST measurements.
    val features=zeros[F64,_,784]([20,784]); val labels=new Array[Int](20,0);
    for (i in 0:20) {
        labels[i]=i%10; val pixels=new Array[Double](784,0.0);
        for (j in 0:32) { pixels[(i%10)*64+j]=1.0; }
        features.set_row(i,pixels);
    }
    val dataset=data.Dataset(features,labels,20);
    val classifier=model.create(42); val again=model.create(42);
    val state=model.optimizer(); val same_state=model.optimizer();
    val shuffle=random.generator(42); val same_shuffle=random.generator(42);
    val initial=model.evaluate(classifier,dataset);
    for (epoch in 0:30) {
        model.train_epoch(classifier,state,dataset,0.1,shuffle,7);
        model.train_epoch(again,same_state,dataset,0.1,same_shuffle,7);
    }
    val trained=model.evaluate(classifier,dataset);
    test.check(test.int,"all ten classes learned",20,trained.correct);
    test.check_true("training lowers loss",trained.loss<initial.loss*0.3);
    test.check(test.array(test.double(0.0)),"seed and shuffle reproducible",classifier.output_weights.to_array(),again.output_weights.to_array());
    val path=test.temp_dir()+"/model.pt"; model.save(classifier,path); val restored=model.load(path);
    test.check(test.array(test.double(1.0e-12)),"hidden matrix round trip",classifier.input_weights.to_array(),restored.input_weights.to_array());
    test.check(test.array(test.double(1.0e-12)),"output matrix round trip",classifier.output_weights.to_array(),restored.output_weights.to_array());
    test.check(test.int,"reloaded predictions",trained.correct,model.evaluate(restored,dataset).correct);
    test.check(test.double(1.0e-12),"reloaded loss",trained.loss,model.evaluate(restored,dataset).loss);
}
def failure_mode(mode:String):Unit {
    val path=test.temp_dir()+"/bad.csv";
    if (mode=="short csv") { fs.write_text(path,"2,0,0\n"); data.load(path,1); }
    if (mode=="bad label") { fs.write_text(path,csv_row(10,0)); data.load(path,1); }
    if (mode=="bad pixel") { fs.write_text(path,csv_row(1,256)); data.load(path,1); }
    if (mode=="extra column") { fs.write_text(path,csv_row(1,0)+",0\n"); data.load(path,1); }
    if (mode=="empty csv") { fs.write_text(path,""); data.load(path,1); }
    if (mode=="long row") { var text="0"; for (i in 0:14) { text=text+text; } fs.write_text(path,text); data.load(path,1); }
    if (mode=="bad index") { fs.write_text(path,csv_row(1,0)); data.image(path,1); }
    if (mode=="short model") { fs.write_text(path,"MULANG-MNIST-MLP-1\n784,256,10\nsigmoid\n"); model.load(path); }
    if (mode=="wrong model version") { fs.write_text(path,"MULANG-MNIST-SOFTMAX-1\n49\n10\n"); model.load(path); }
    if (mode=="wrong model shape") {
        tensor.save(tensor.state_dict([tensor.parameter("fc1.weight",zeros[F64,1,1]()),
            tensor.parameter("fc1.bias",zeros[F64,256]()),
            tensor.parameter("fc2.weight",zeros[F64,10,256]()),
            tensor.parameter("fc2.bias",zeros[F64,10]())]),path);
        model.load(path);
    }
    if (mode=="overflowing scores") {
        val classifier=model.create(42); val inputs=new Array[Double](784,0.0);
        classifier.output_weights.fill_uniform(42,1.0e308,1.0e308);
        model.predict(classifier,inputs,0);
    }
    if (mode=="zero epochs") { app.run(["train","--epochs","0"]); }
    if (mode=="zero batch") { app.run(["train","--batch-size","0"]); }
    if (mode=="bad rate") { app.run(["train","--rate","nan"]); }
    if (mode=="bad seed") { app.run(["train","--seed","0"]); }
    if (mode=="duplicate option") { app.run(["train","--data","a","--data","b"]); }
    if (mode=="unknown option") { app.run(["evaluate","--epochs","1"]); }
    if (mode=="missing data") { app.run(["train"]); }
}
def rejected_inputs(u:Unit):Unit {
    val modes=["short csv","bad label","bad pixel","extra column","empty csv","long row","bad index","short model","wrong model version","wrong model shape","overflowing scores","zero epochs","zero batch","bad rate","bad seed","duplicate option","unknown option","missing data"];
    val messages=["785","allowed range","allowed range","exactly 785","empty","too long","out of range","truncated","unsupported","shape","finite","positive integer","positive integer","learning rate","positive integer","duplicate option","unknown option","required"];
    for (i in 0:modes.length()) {
        val result=process.capture([process.executable(),process.bytecode(),modes[i]],process.working_directory(),["MULANG_TEST_CASE","","MULANG_TEST_REPORT",""]);
        test.check_true(modes[i]+" rejected",result.status!=0); test.check_contains(modes[i],messages[i],result.stderr);
    }
}
val args=util.arguments();
if (args.length()>0) { failure_mode(args[0]); }
else { test.run("mnist",[test.group("MLP",[test.test_case("normalization",normalization),test.test_case("CSV loading",csv_loading),test.test_case("CSV blocks",csv_blocks),test.test_case("stable softmax",stable_softmax),test.test_case("finite difference gradients",gradients),test.test_case("AD matches manual updates",autodiff_updates),test.test_case("learning and model round trip",learning_and_model),test.test_case("invalid inputs",rejected_inputs)])]); }
