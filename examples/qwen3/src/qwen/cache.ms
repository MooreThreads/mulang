module qwen.cache;
import std.tensor.resident as tensor;
from std.tensor import F32;
from std.tensor.resident import Value;
import qwen.util as util;

# Cache policy lives in Mulang, just as KVCache/current_pos live in Python.
# Native code only supplies general allocation, views and row-copy operators.
export record Cache {
    keys:Array[Value[Tensor[F32,_,8,128]]],
    values:Array[Value[Tensor[F32,_,8,128]]],
    capacity:Int, var position:Int
}
export def create(region:tensor.Region,layers:Int,capacity:Int):Cache {
    val keys=new Array[Value[Tensor[F32,_,8,128]]](layers,tensor.zeros[_,8,128](region,[capacity,8,128]));
    val values=new Array[Value[Tensor[F32,_,8,128]]](layers,tensor.zeros[_,8,128](region,[capacity,8,128]));
    for(i in 1:layers) { keys[i]=tensor.zeros[_,8,128](region,[capacity,8,128]);values[i]=tensor.zeros[_,8,128](region,[capacity,8,128]); }
    return Cache(keys,values,capacity,0);
}
export def length(cache:Cache,count:Int):Int {
    if(count<1 or cache.position>cache.capacity-count) {util.fail("empty input or KV cache capacity exceeded");}
    return cache.position+count;
}
export def append[T:Int](cache:Cache,layer:Int,key:Value[Tensor[F32,T,8,128]],value:Value[Tensor[F32,T,8,128]]):Unit {
    tensor.copy_rows(cache.position,key,cache.keys[layer]);
    tensor.copy_rows(cache.position,value,cache.values[layer]);
}
export def advance(var cache:Cache,count:Int):Unit { cache.position=length(cache,count); }
export def reset(var cache:Cache):Unit { cache.position=0; }
