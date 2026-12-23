module othello.network;

import std.tensor as tensor;
import std.process as process;
from std.tensor import F32;
import std.tensor.resident as r;
from std.tensor.resident import Value;
import othello.board as board;
import othello.evaluation as evaluation;
import othello.profiling as profiling;
from othello.evaluation import Evaluation,input;

# Parameter containers only; evaluation is ordinary function composition.
export record Norm[T] { weight:T, bias:T, mean:T, variance:T }
def norm512():Norm[Tensor[F32,512]] {
    return Norm(tensor.zeros[F32,512](),tensor.zeros[F32,512](),tensor.zeros[F32,512](),tensor.zeros[F32,512]());
}
def norm1024():Norm[Tensor[F32,1024]] {
    return Norm(tensor.zeros[F32,1024](),tensor.zeros[F32,1024](),tensor.zeros[F32,1024](),tensor.zeros[F32,1024]());
}
export record Weights {
    conv1:Tensor[F32,512,1,3,3], bias1:Tensor[F32,512], bn1:Norm[Tensor[F32,512]],
    conv2:Tensor[F32,512,512,3,3], bias2:Tensor[F32,512], bn2:Norm[Tensor[F32,512]],
    conv3:Tensor[F32,512,512,3,3], bias3:Tensor[F32,512], bn3:Norm[Tensor[F32,512]],
    conv4:Tensor[F32,512,512,3,3], bias4:Tensor[F32,512], bn4:Norm[Tensor[F32,512]],
    fc1:Tensor[F32,8192,1024], fc_bias1:Tensor[F32,1024], fc_bn1:Norm[Tensor[F32,1024]],
    fc2:Tensor[F32,1024,512], fc_bias2:Tensor[F32,512], fc_bn2:Norm[Tensor[F32,512]],
    policy:Tensor[F32,512,65], policy_bias:Tensor[F32,65],
    value:Tensor[F32,512,1], value_bias:Tensor[F32,1]
}
def norm_parameters[D:F32,C:Int](name:String,norm:Norm[Tensor[D,C]]):Array[tensor.Parameter] {
    return [tensor.parameter(name+".weight",norm.weight),tensor.parameter(name+".bias",norm.bias),
            tensor.parameter(name+".running_mean",norm.mean),tensor.parameter(name+".running_var",norm.variance)];
}
def parameters(model:Weights):Array[tensor.Parameter] {
    # Transposed destinations accept PyTorch [out,in] dense matrices directly.
    val base=[tensor.parameter("conv1.weight",model.conv1),tensor.parameter("conv1.bias",model.bias1),
        tensor.parameter("conv2.weight",model.conv2),tensor.parameter("conv2.bias",model.bias2),
        tensor.parameter("conv3.weight",model.conv3),tensor.parameter("conv3.bias",model.bias3),
        tensor.parameter("conv4.weight",model.conv4),tensor.parameter("conv4.bias",model.bias4),
        tensor.parameter("fc1.weight",model.fc1.transpose()),tensor.parameter("fc1.bias",model.fc_bias1),
        tensor.parameter("fc2.weight",model.fc2.transpose()),tensor.parameter("fc2.bias",model.fc_bias2),
        tensor.parameter("fc3.weight",model.policy.transpose()),tensor.parameter("fc3.bias",model.policy_bias),
        tensor.parameter("fc4.weight",model.value.transpose()),tensor.parameter("fc4.bias",model.value_bias)];
    val norms=[norm_parameters("bn1",model.bn1),norm_parameters("bn2",model.bn2),
        norm_parameters("bn3",model.bn3),norm_parameters("bn4",model.bn4),
        norm_parameters("fc_bn1",model.fc_bn1),norm_parameters("fc_bn2",model.fc_bn2)];
    val all=new Array[tensor.Parameter](40,base[0]);
    for(i in 0:16) { all[i]=base[i]; }
    for(i in 0:6) { for(j in 0:4) { all[16+4*i+j]=norms[i][j]; } }
    return all;
}
export def configured_device():tensor.Device {
    var name=process.environment("OTHELLO_DEVICE");if(name=="") { name="auto"; }
    return tensor.device(name);
}
export def device_label(location:tensor.Device):String {
    if(location.kind==1) { return "CPU"; }
    if(location.kind==2) { return "MUSA "+tensor.gpu_device_name(location.index); }
    if(tensor.is_gpu_available()) { return "auto: MUSA / CPU"; }
    return "CPU";
}
export def weights_from_state(state:tensor.StateDict):Weights {
    val watch=profiling.start("weights");
    val model=Weights(tensor.zeros[F32,512,1,3,3](),tensor.zeros[F32,512](),norm512(),
        tensor.zeros[F32,512,512,3,3](),tensor.zeros[F32,512](),norm512(),
        tensor.zeros[F32,512,512,3,3](),tensor.zeros[F32,512](),norm512(),
        tensor.zeros[F32,512,512,3,3](),tensor.zeros[F32,512](),norm512(),
        tensor.zeros[F32,8192,1024](),tensor.zeros[F32,1024](),norm1024(),
        tensor.zeros[F32,1024,512](),tensor.zeros[F32,512](),norm512(),
        tensor.zeros[F32,512,65](),tensor.zeros[F32,65](),tensor.zeros[F32,512,1](),tensor.zeros[F32,1]());
    profiling.mark(watch,"allocate_host_tensors");
    tensor.load_state_dict(parameters(model),state);
    profiling.mark(watch,"validate_and_copy_parameters");return model;
}
export def load_weights(path:String):Weights {return weights_from_state(tensor.load(path));}

# Four saved vectors per normalization layer, shared on the selected device.
# Packing involves only a few thousand values and happens once at model load.
def norm_values512(norm:Norm[Tensor[F32,512]]):Tensor[F32,4,512] {
    val result=new Array[Float](2048,0.0f);val gamma=norm.weight.to_array();val beta=norm.bias.to_array();
    val mean=norm.mean.to_array();val variance=norm.variance.to_array();
    for(i in 0:512) {result[i]=gamma[i];result[512+i]=beta[i];result[1024+i]=mean[i];result[1536+i]=variance[i];}
    return tensor.from_array[F32,4,512](result);
}
def norm_values1024(norm:Norm[Tensor[F32,1024]]):Tensor[F32,4,1024] {
    val result=new Array[Float](4096,0.0f);val gamma=norm.weight.to_array();val beta=norm.bias.to_array();
    val mean=norm.mean.to_array();val variance=norm.variance.to_array();
    for(i in 0:1024) {result[i]=gamma[i];result[1024+i]=beta[i];result[2048+i]=mean[i];result[3072+i]=variance[i];}
    return tensor.from_array[F32,4,1024](result);
}
export record Model {
    region:r.Region,device:tensor.Device,
    conv1:Value[Tensor[F32,512,1,3,3]],bias1:Value[Tensor[F32,512]],bn1:Value[Tensor[F32,4,512]],
    conv2:Value[Tensor[F32,512,512,3,3]],bias2:Value[Tensor[F32,512]],bn2:Value[Tensor[F32,4,512]],
    conv3:Value[Tensor[F32,512,512,3,3]],bias3:Value[Tensor[F32,512]],bn3:Value[Tensor[F32,4,512]],
    conv4:Value[Tensor[F32,512,512,3,3]],bias4:Value[Tensor[F32,512]],bn4:Value[Tensor[F32,4,512]],
    fc1:Value[Tensor[F32,1024,8192]],fc_bias1:Value[Tensor[F32,1024]],fc_bn1:Value[Tensor[F32,4,1024]],
    fc2:Value[Tensor[F32,512,1024]],fc_bias2:Value[Tensor[F32,512]],fc_bn2:Value[Tensor[F32,4,512]],
    policy:Value[Tensor[F32,65,512]],policy_bias:Value[Tensor[F32,65]],
    value:Value[Tensor[F32,1,512]],value_bias:Value[Tensor[F32,1]]
}
export def prepare_on(location:tensor.Device,host:Weights):Model {
    val watch=profiling.start("prepare");
    # AUTO requires the compatible resident plugin, MUSA, muBLAS and muDNN.
    # Missing GPU/backend libraries select CPU before any parameter upload.
    val region=r.persistent(location);
    profiling.mark(watch,"open_device_region");
    val result=Model(region,region.device,
        r.upload(region,host.conv1),r.upload(region,host.bias1),r.upload(region,norm_values512(host.bn1)),
        r.upload(region,host.conv2),r.upload(region,host.bias2),r.upload(region,norm_values512(host.bn2)),
        r.upload(region,host.conv3),r.upload(region,host.bias3),r.upload(region,norm_values512(host.bn3)),
        r.upload(region,host.conv4),r.upload(region,host.bias4),r.upload(region,norm_values512(host.bn4)),
        r.upload(region,host.fc1.transpose()),r.upload(region,host.fc_bias1),r.upload(region,norm_values1024(host.fc_bn1)),
        r.upload(region,host.fc2.transpose()),r.upload(region,host.fc_bias2),r.upload(region,norm_values512(host.fc_bn2)),
        r.upload(region,host.policy.transpose()),r.upload(region,host.policy_bias),r.upload(region,host.value.transpose()),r.upload(region,host.value_bias));
    profiling.mark(watch,"upload_parameters_and_pack_norms");
    r.synchronize(region);profiling.mark(watch,"upload_completion");return result;
}
export def load_on(location:tensor.Device,path:String):Model {return prepare_on(location,load_weights(path));}
export def load(path:String):Model {return load_on(configured_device(),path);}
export def release(model:Model):Unit {r.close(model.region);}
# One function-composition graph serves CPU and GPU; C++ contains no network.
export def forward(model:Model,boards:Tensor[F32,1,1,8,8],trace:String):Evaluation {
    val watch=profiling.start("forward");
    val frame=r.open(model.device);val x=r.upload(frame,boards);
    profiling.stage(watch,frame,"input_upload");
    val c1=x |> r.conv2d(model.conv1,model.bias1,1) |> r.batch_norm_eval(model.bn1,0.00001) |> r.relu;
    profiling.stage(watch,frame,"conv1_bn_relu");
    val c2=c1 |> r.conv2d(model.conv2,model.bias2,1) |> r.batch_norm_eval(model.bn2,0.00001) |> r.relu;
    profiling.stage(watch,frame,"conv2_bn_relu");
    val c3=c2 |> r.conv2d(model.conv3,model.bias3,0) |> r.batch_norm_eval(model.bn3,0.00001) |> r.relu;
    profiling.stage(watch,frame,"conv3_bn_relu");
    val c4=c3 |> r.conv2d(model.conv4,model.bias4,0) |> r.batch_norm_eval(model.bn4,0.00001) |> r.relu;
    profiling.stage(watch,frame,"conv4_bn_relu");
    val flat=c4 |> r.reshape(r.shape[1,8192]([1,8192]));
    val hidden=flat |> r.affine(model.fc1,model.fc_bias1) |> r.batch_norm_eval(model.fc_bn1,0.00001) |> r.relu;
    profiling.stage(watch,frame,"fc1_bn_relu");
    val features=hidden |> r.affine(model.fc2,model.fc_bias2) |> r.batch_norm_eval(model.fc_bn2,0.00001) |> r.relu;
    profiling.stage(watch,frame,"fc2_bn_relu");
    val policy=features |> r.affine(model.policy,model.policy_bias) |> r.softmax;
    profiling.stage(watch,frame,"policy_head");
    val value=features |> r.affine(model.value,model.value_bias) |> r.tanh;
    profiling.stage(watch,frame,"value_head");
    val probabilities=r.to_host(policy);val score=r.to_host(value);
    profiling.mark(watch,"download_and_wait");
    if(trace!="") {
        tensor.save(tensor.state_dict([tensor.parameter("conv1",r.to_host(c1)),tensor.parameter("conv2",r.to_host(c2)),
            tensor.parameter("conv3",r.to_host(c3)),tensor.parameter("conv4",r.to_host(c4)),tensor.parameter("fc1",r.to_host(hidden)),
            tensor.parameter("fc2",r.to_host(features)),tensor.parameter("policy",probabilities),tensor.parameter("value",score)]),trace);
    }
    r.close(frame);val raw=probabilities.to_array();val output=new Array[Double](65,0.0);
    for(i in 0:65) {output[i]=cvtDouble(raw[i]);}
    profiling.mark(watch,"close_and_convert");return Evaluation(output,cvtDouble(score.get(0,0)));
}
export def predict(model:Model,game:board.Game):Evaluation {return forward(model,input(game),"");}

# Host-only forward used by CPU worker tasks. The weights are read-only and may
# be borrowed by several tasks through spawn_shared; every call allocates its
# own activations.
export def forward_host(weights:Weights,boards:Tensor[F32,1,1,8,8]):Evaluation {
    val c1=boards |> tensor.conv2d(weights.conv1,weights.bias1,1) |> tensor.batch_norm_eval(weights.bn1.weight,weights.bn1.bias,weights.bn1.mean,weights.bn1.variance,0.00001) |> tensor.relu;
    val c2=c1 |> tensor.conv2d(weights.conv2,weights.bias2,1) |> tensor.batch_norm_eval(weights.bn2.weight,weights.bn2.bias,weights.bn2.mean,weights.bn2.variance,0.00001) |> tensor.relu;
    val c3=c2 |> tensor.conv2d(weights.conv3,weights.bias3,0) |> tensor.batch_norm_eval(weights.bn3.weight,weights.bn3.bias,weights.bn3.mean,weights.bn3.variance,0.00001) |> tensor.relu;
    val c4=c3 |> tensor.conv2d(weights.conv4,weights.bias4,0) |> tensor.batch_norm_eval(weights.bn4.weight,weights.bn4.bias,weights.bn4.mean,weights.bn4.variance,0.00001) |> tensor.relu;
    val flat=tensor.assert_shape[F32,1,8192](c4 |> tensor.flatten);
    val hidden=flat |> tensor.linear(weights.fc1,weights.fc_bias1) |> tensor.batch_norm_eval(weights.fc_bn1.weight,weights.fc_bn1.bias,weights.fc_bn1.mean,weights.fc_bn1.variance,0.00001) |> tensor.relu;
    val features=hidden |> tensor.linear(weights.fc2,weights.fc_bias2) |> tensor.batch_norm_eval(weights.fc_bn2.weight,weights.fc_bn2.bias,weights.fc_bn2.mean,weights.fc_bn2.variance,0.00001) |> tensor.relu;
    val policy=features |> tensor.linear(weights.policy,weights.policy_bias) |> tensor.softmax;
    val value=features |> tensor.linear(weights.value,weights.value_bias) |> tensor.tanh;
    val raw=policy.to_array();val output=new Array[Double](65,0.0);
    for(i in 0:65) {output[i]=cvtDouble(raw[i]);}
    return Evaluation(output,cvtDouble(value.get(0,0)));
}
export def predict_host(weights:Weights,game:board.Game):Evaluation {return forward_host(weights,input(game));}
# Worker-safe encoding: no module-level board constants are read, so isolated
# tasks can evaluate a position without a global-access failure.
export def predict_cells(weights:Weights,cells:Array[Int],turn:Int):Evaluation {
    val values=new Array[Float](64,0.0f);
    for(i in 0:64) {
        if(cells[i]==turn) { values[i]=1.0f; }
        if(cells[i]==3-turn) { values[i]=-1.0f; }
    }
    return forward_host(weights,tensor.from_array[F32,1,1,8,8](values));
}
