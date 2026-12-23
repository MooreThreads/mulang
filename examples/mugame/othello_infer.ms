# Native CPU/muDNN inference. Only the checkpoint importer uses Python.
import othello.network as network;
import othello.evaluation as evaluation;
import othello.search as search;
import othello.board as board;
import othello.util as util;
import std.string as str;

val args=util.arguments();
if(args.length()<1 or args.length()>5) {
    util.fail("usage: othello_infer MODEL.pt [SIMULATIONS=50 [BOARD_64_DIGITS [TURN=1 [TRACE.pt]]]]");
}
var simulations=50;
if(args.length()>1) { simulations=util.natural(args[1],10000); }
val game=board.create();
if(args.length()>2) {
    if(str.length(args[2])!=64) { util.fail("board must have 64 cells: 0 empty, 1 black, 2 white"); }
    for(i in 0:64) {
        val digit=str.byte_at(args[2],i)-48;
        if(digit<0 or digit>2) { util.fail("invalid board cell"); }
        game.cells[i]=digit;
    }
}
if(args.length()>3) {
    val turn=util.natural(args[3],2);
    if(turn<1) { util.fail("turn must be 1 or 2"); }
    game.turn=turn;
}
var trace="";if(args.length()>4) { trace=args[4]; }
val model=network.load(args[0]);
val prediction=network.forward(model,evaluation.input(game),trace);
def predict(position:board.Game):evaluation.Evaluation { return network.predict(model,position); }
val result=search.run(predict,game,simulations,1.0);
print("{\"device\":\"%s\",\"value\":%s,\"policy\":["%(network.device_label(model.device),prediction.value));
for(i in 0:65) {
    var prefix=",";if(i==0) { prefix=""; }
    print("%s%s"%(prefix,prediction.policy[i]));
}
print("],\"action\":%d,\"visits\":["%(search.action(result),));
for(i in 0:65) {
    var prefix=",";if(i==0) { prefix=""; }
    print("%s%d"%(prefix,result.root.visits[i]));
}
print("]}");
network.release(model);
