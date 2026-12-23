module std.tokenizer;
import std.string as str;
# Byte-level BPE with Unicode pre-tokenization and optional NFC normalization.
# Handles belong to their creating thread. piece returns bytes; concatenate
# pieces before interpreting UTF-8 (a token can end in the middle of a character).
export extern def open(path:String):Int;
extern def _encode(handle:Int,text:String):String;
export extern def piece(handle:Int,id:Int):String;
export extern def close(handle:Int):Unit;
export def encode(handle:Int,text:String):Array[Int] {
    val encoded=_encode(handle,text);var position=0;var count=0;
    while(position<str.length(encoded) and str.byte_at(encoded,position)!=10) { count=count*10+str.byte_at(encoded,position)-48;position+=1; }
    position+=1;val result=new Array[Int](count,0);
    for(i in 0:count) {
        var value=0;
        while(position<str.length(encoded) and str.byte_at(encoded,position)!=10) { value=value*10+str.byte_at(encoded,position)-48;position+=1; }
        position+=1;result[i]=value;
    }
    return result;
}
export def decode(handle:Int,ids:Array[Int]):String {
    var text="";for(i in 0:ids.length()) { text=text+piece(handle,ids[i]); }return text;
}
