module othello.search;

# PUCT search adapted from alpha-zero-general/MCTS.py (MIT; see NOTICE).
# The predictor is a function, so search also works with deterministic test nets.
import othello.board as board;
from othello.evaluation import Evaluation;
import std.hash_map as map;
import std.hash as hash;
import std.math as math;
from std.list import Some, None;

export record Node {
    game:board.Game, legal:Array[Bool], prior:Array[Double], visits:Array[Int], q:Array[Double],
    var total:Int, var expanded:Bool, terminal:Bool, outcome:Double
}
export record Search {
    predict:board.Game -> Evaluation, cpuct:Double,
    nodes:map.HashMap[String,Node], root:Node, var simulations:Int
}
export def snapshot(game:board.Game):board.Game {
    val cells=new Array[Int](64,0);
    for(i in 0:64) { cells[i]=game.cells[i]; }
    return board.Game(cells,game.turn,game.finished,game.winner,game.passed,game.last_move,game.moves);
}
export def canonical_key(game:board.Game):String {
    var key="";
    for(i in 0:64) {
        if(game.cells[i]==0) { key=key+"0"; }
        else { if(game.cells[i]==game.turn) { key=key+"1"; } else { key=key+"2"; } }
    }
    return key;
}
def equal(left:String):String -> Bool { return $right:String=>left==right; }
def node(game:board.Game):Node {
    val valid=new Array[Bool](65,false);var count=0;
    for(i in 0:64) {
        valid[i]=board.legal(game,i/8,i%8,game.turn);
        if(valid[i]) { count+=1; }
    }
    val terminal=count==0 and board.first_move(game,3-game.turn)<0;
    if(count==0 and not terminal) { valid[64]=true; }
    var outcome=0.0;
    if(terminal) {
        val difference=board.count(game,game.turn)-board.count(game,3-game.turn);
        if(difference>0) { outcome=1.0; }
        if(difference<0) { outcome=-1.0; }
    }
    return Node(snapshot(game),valid,new Array[Double](65,0.0),new Array[Int](65,0),new Array[Double](65,0.0),0,false,terminal,outcome);
}
export def create(predict:board.Game -> Evaluation,game:board.Game,cpuct:Double):Search {
    val root=node(game);val nodes=map.create[String,Node](1021);
    map.put(nodes,canonical_key(game),root,hash.hash_string,equal);
    return Search(predict,cpuct,nodes,root,0);
}
def lookup(search:Search,game:board.Game):Node {
    val key=canonical_key(game);
    match map.get(search.nodes,key,hash.hash_string,equal) {
        case Some { value } => return value;
        case None => {
            val result=node(game);map.put(search.nodes,key,result,hash.hash_string,equal);return result;
        }
    }
}
def simulate(search:Search,current:Node):Double {
    if(current.terminal) { return -current.outcome; }
    if(not current.expanded) {
        val evaluation=search.predict(current.game);var total=0.0;var count=0;
        for(i in 0:65) {
            if(current.legal[i]) {
                count+=1;
                val p=evaluation.policy[i];
                if(math.isfinite(p) and p>0.0) { current.prior[i]=p;total+=p; }
            }
        }
        for(i in 0:65) {
            if(current.legal[i]) {
                if(total>0.0) { current.prior[i]=current.prior[i]/total; }
                else { current.prior[i]=1.0/cvtDouble(count); }
            }
        }
        current.expanded=true;return -evaluation.value;
    }
    var best=-1;var score=-1.0e100;
    for(i in 0:65) {
        if(current.legal[i]) {
            var u=search.cpuct*current.prior[i]*math.sqrt(cvtDouble(current.total)+0.00000001);
            if(current.visits[i]>0) {
                u=current.q[i]+search.cpuct*current.prior[i]*math.sqrt(cvtDouble(current.total))/cvtDouble(1+current.visits[i]);
            }
            if(u>score) { score=u;best=i; }
        }
    }
    val next=snapshot(current.game);
    if(best==64) { next.turn=3-next.turn; }
    else { board.play_unsettled(next,best/8,best%8); }
    val value=simulate(search,lookup(search,next));
    val n=current.visits[best];
    current.q[best]=(cvtDouble(n)*current.q[best]+value)/cvtDouble(n+1);
    current.visits[best]=n+1;current.total+=1;
    return -value;
}
# One simulation per call lets a UI poll input between CPU predictions.
export def step(search:Search):Unit { simulate(search,search.root);search.simulations+=1; }
export def action(search:Search):Int {
    var best=-1;var visits=-1;var prior=-1.0;
    for(i in 0:65) {
        if(search.root.legal[i]) {
            val n=search.root.visits[i];val p=search.root.prior[i];
            if(n>visits or (n==visits and p>prior)) { best=i;visits=n;prior=p; }
        }
    }
    return best;
}
export def run(predict:board.Game -> Evaluation,game:board.Game,simulations:Int,cpuct:Double):Search {
    val search=create(predict,game,cpuct);
    for(i in 0:simulations) { step(search); }
    return search;
}
