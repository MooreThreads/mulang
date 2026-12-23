import qwen.model as qwen;
import qwen.util as util;
import std.tokenizer as tokenizer;
import std.tensor as tensor;
import std.io as io;
import std.process as process;
import std.fs as fs;

val args=util.arguments();
if(args.length()<1 or args.length()>4) { util.fail("usage: qwen3 MODEL_DIR [PROMPT [MAX_NEW_TOKENS=16 [DEVICE=auto]]]"); }
var prompt="The capital of France is";if(args.length()>1) { prompt=args[1]; }
var maximum=16;if(args.length()>2) { maximum=util.natural(args[2],40960); }
var device="auto";if(args.length()>3) { device=args[3]; }
val encoder=tokenizer.open(args[0]+"/tokenizer.bin");
val input=tokenizer.encode(encoder,prompt);
if(input.length()==0) { util.fail("prompt must contain at least one token"); }
val model=qwen.load(args[0],tensor.device(device),input.length()+maximum);
def emit(token:Int):Unit { io.write_all(tokenizer.piece(encoder,token)); }
io.write_all(prompt);
val tokens=qwen.generate(model,input,maximum,emit,process.environment("QWEN_TRACE"));
io.write_all("\n");
val report=process.environment("QWEN_TOKENS");
if(report!="") {
    var text="";for(i in 0:tokens.length()) { text=text+"%d\n"%(tokens[i],); }fs.write_text(report,text);
}
qwen.release(model);tokenizer.close(encoder);
