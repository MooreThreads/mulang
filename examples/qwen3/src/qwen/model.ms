module qwen.model;

import std.tensor as tensor;
import std.tensor.ops as ops;
import std.tensor.resident as resident;
import qwen.cache as cache;
from std.tensor import F32;
from std.tensor.ops import Packed;
from std.tensor.resident import Value,linear,rms_norm,silu,multiply,add,rope,attention;
import std.json as json;
import std.fs as fs;
import qwen.util as util;

# Records contain parameters and cache only. Evaluation uses function composition.
record Block {
    query:Packed[Tensor[F32,2048,1024]], key:Packed[Tensor[F32,1024,1024]],
    value:Packed[Tensor[F32,1024,1024]], output:Packed[Tensor[F32,1024,2048]],
    gate:Packed[Tensor[F32,3072,1024]], up:Packed[Tensor[F32,3072,1024]],
    down:Packed[Tensor[F32,1024,3072]],
    norm1:Value[Tensor[F32,1024]], norm2:Value[Tensor[F32,1024]],
    qnorm:Value[Tensor[F32,128]], knorm:Value[Tensor[F32,128]]
}
export record Model {
    region:resident.Region, device:tensor.Device, embedding:Packed[Tensor[F32,151936,1024]],
    blocks:Array[Block], scale:Value[Tensor[F32,1024]], head:Packed[Tensor[F32,151936,1024]],
    history:cache.Cache
}
def parameter_path(directory:String,parameters:Int,name:String):String {
    val entry=json.get(parameters,name);
    if(entry==0) { util.fail("missing parameter: "+name); }
    return directory+"/"+json.text(json.get(entry,"file"));
}
export def load(directory:String,location:tensor.Device,capacity:Int):Model {
    # One selected device for weights, activations and cache. Operators keep
    # their data there until an explicit scalar/readback boundary.
    val region=resident.persistent(location);val placement=region.device;
    if(capacity<1 or capacity>40960) { util.fail("context capacity must be 1..40960"); }
    val document=json.parse(fs.read_text(directory+"/manifest.json"),"model manifest");
    if(document==0) { util.fail(json.error()); }
    if(json.text(json.get(document,"format"))!="mulang-f32-matrices-v1" or json.text(json.get(document,"runtime_dtype"))!="float32") { util.fail("unsupported model manifest format or dtype"); }
    val parameters=json.get(document,"parameters");
    def path(name:String):String { return parameter_path(directory,parameters,name); }
    val embedding=ops.load_matrix[151936,1024](placement,path("tok_emb.weight"),[151936,1024]);
    def load_block(i:Int):Block {
        val prefix="trf_blocks.%d."%(i,);
        return Block(
            ops.load_matrix[2048,1024](placement,path(prefix+"att.W_query.weight"),[2048,1024]),
            ops.load_matrix[1024,1024](placement,path(prefix+"att.W_key.weight"),[1024,1024]),
            ops.load_matrix[1024,1024](placement,path(prefix+"att.W_value.weight"),[1024,1024]),
            ops.load_matrix[1024,2048](placement,path(prefix+"att.out_proj.weight"),[1024,2048]),
            ops.load_matrix[3072,1024](placement,path(prefix+"ff.fc1.weight"),[3072,1024]),
            ops.load_matrix[3072,1024](placement,path(prefix+"ff.fc2.weight"),[3072,1024]),
            ops.load_matrix[1024,3072](placement,path(prefix+"ff.fc3.weight"),[1024,3072]),
            resident.upload(region,ops.read_f32[1024](path(prefix+"norm1.scale"),[1024])),
            resident.upload(region,ops.read_f32[1024](path(prefix+"norm2.scale"),[1024])),
            resident.upload(region,ops.read_f32[128](path(prefix+"att.q_norm.scale"),[128])),
            resident.upload(region,ops.read_f32[128](path(prefix+"att.k_norm.scale"),[128])));
    }
    val blocks=new Array[Block](28,load_block(0));
    for(i in 1:28) { blocks[i]=load_block(i); }
    val scale=resident.upload(region,ops.read_f32[1024](path("final_norm.scale"),[1024]));
    val head=ops.load_matrix[151936,1024](placement,path("out_head.weight"),[151936,1024]);
    json.release(document);
    return Model(region,placement,embedding,blocks,scale,head,cache.create(region,28,capacity));
}
export def release(model:Model):Unit {
    resident.close(model.region);
    ops.release(model.embedding);ops.release(model.head);
    for(i in 0:model.blocks.length()) {
        val b=model.blocks[i];ops.release(b.query);ops.release(b.key);ops.release(b.value);
        ops.release(b.output);ops.release(b.gate);ops.release(b.up);ops.release(b.down);
    }
}
export def reset(var model:Model):Unit { cache.reset(model.history); }
export record Pass { region:resident.Region, logits:Value[Tensor[F32,_,151936]] }
export def close(pass:Pass):Unit { resident.close(pass.region); }
export def evaluate(var model:Model,ids:Array[Int],trace:String):Pass {
    val count=ids.length();val start=model.history.position;val length=cache.length(model.history,count);
    val region=resident.open(model.device);
    var hidden=resident.embedding(region,model.embedding,ids);
    for(i in 0:28) {
        val b=model.blocks[i];
        val normalized=hidden |> rms_norm(b.norm1,0.000001);
        val q=normalized |> linear(b.query);
        val k=normalized |> linear(b.key);
        val v=normalized |> linear(b.value);
        val qnorm=resident.reshape(resident.shape[_,128]([count*16,128]),q) |> rms_norm(b.qnorm,0.000001);
        val knorm=resident.reshape(resident.shape[_,128]([count*8,128]),k) |> rms_norm(b.knorm,0.000001);
        val query=resident.reshape(resident.shape[_,16,128]([count,16,128]),qnorm) |> rope(start,1000000.0);
        val key=resident.reshape(resident.shape[_,8,128]([count,8,128]),knorm) |> rope(start,1000000.0);
        cache.append(model.history,i,key,resident.reshape(resident.shape[_,8,128]([count,8,128]),v));
        val context=query |> attention(model.history.keys[i],model.history.values[i],length,true);
        val attended=resident.reshape(resident.shape[_,2048]([count,2048]),context) |> linear(b.output);
        val residual=hidden |> add(attended);
        val ffinput=residual |> rms_norm(b.norm2,0.000001);
        val gate=ffinput |> linear(b.gate) |> silu;
        val up=ffinput |> linear(b.up);
        val output=gate |> multiply(up) |> linear(b.down);
        hidden=residual |> add(output);
        if(trace!="") { tensor.save(tensor.state_dict([tensor.parameter("hidden",resident.to_host(hidden))]),trace+".block%d.pt"%(i,)); }
    }
    cache.advance(model.history,count);
    # Only the final position needs vocabulary logits during generation.
    val last=hidden |> resident.slice_rows(count-1,1) |> rms_norm(model.scale,0.000001) |> linear(model.head);
    if(trace!="") { tensor.save(tensor.state_dict([tensor.parameter("logits",resident.to_host(last))]),trace+".logits.pt"); }
    return Pass(region,last);
}
export def forward(var model:Model,ids:Array[Int],trace:String):Tensor[F32,_,151936] {
    val pass=evaluate(model,ids,trace);val logits=resident.to_host(pass.logits);close(pass);return logits;
}
export def generate(var model:Model,prompt:Array[Int],maximum:Int,consume:Int->Unit,trace:String):Array[Int] {
    if(maximum<1) { return new Array[Int](0); }
    var pass=evaluate(model,prompt,trace);
    val result=new Array[Int](maximum,0);var count=0;
    while(count<maximum) {
        val token=resident.argmax(pass.logits);close(pass);result[count]=token;count+=1;
        consume(token);
        if(token==151643 or count==maximum) { break; }
        var steptrace="";if(trace!="") { steptrace=trace+".decode%d"%(count,); }
        pass=evaluate(model,[token],steptrace);
    }
    val tokens=new Array[Int](count,0);for(i in 0:count) { tokens[i]=result[i]; }return tokens;
}
