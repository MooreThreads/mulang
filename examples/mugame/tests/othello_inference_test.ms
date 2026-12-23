import std.tensor as tensor;
from std.tensor import F32,F64,conv2d,batch_norm_eval,relu,flatten,linear,tanh,log_softmax;
import std.test as test;
import std.math as math;
import othello.board as board;
import othello.evaluation as network;
import othello.search as search;

def operators(u:Unit):Unit {
    val input=tensor.from_array[F64,1,1,3,3]([1.0,2.0,3.0,4.0,5.0,6.0,7.0,8.0,9.0]);
    val weight=tensor.from_array[F64,1,1,2,2]([1.0,0.0,0.0,-1.0]);
    val bias=tensor.ones[F64,1]();
    val convolved=input |> conv2d(weight,bias,0);
    test.check(test.array(test.int),"convolution shape",[1,1,2,2],convolved.shape());
    test.check(test.array(test.double(0.0)),"convolution bias",[-3.0,-3.0,-3.0,-3.0],convolved.to_array());
    test.check(test.array(test.double(0.0)),"relu output",[0.0,0.0,0.0,0.0],relu(convolved).to_array());
    test.check(test.double(0.0),"activation retains input",-3.0,convolved.get(0,0,0,0));
    val flat=tensor.assert_shape[F64,1,4](flatten(convolved));
    val output=flat |> linear(tensor.ones[F64,4,1](),tensor.zeros[F64,1]()) |> tanh;
    test.check(test.double(1.0e-12),"functional dense head",math.tanh(-12.0),output.get(0,0));
    val bn=convolved |> batch_norm_eval(bias,bias,bias,bias,0.00001);
    test.check(test.double(1.0e-12),"eval saved statistics",-4.0/math.sqrt(1.00001)+1.0,bn.get(0,0,0,0));
    val logp=tensor.from_array[F64,1,3]([1000.0,1001.0,1002.0]) |> log_softmax;
    test.check(test.double(1.0e-12),"stable log probabilities",1.0,math.exp(logp.get(0,0))+math.exp(logp.get(0,1))+math.exp(logp.get(0,2)));
    val f32=tensor.full[F32,1,1,3,3](cvtFloat(2.0)) |> conv2d(tensor.ones[F32,1,1,2,2](),tensor.zeros[F32,1](),0) |> relu;
    test.check(test.double(0.0),"float32 convolution",8.0,cvtDouble(f32.get(0,0,0,0)));
    val empty=tensor.zeros[F64,0,2,3,3]() |> flatten;
    test.check(test.array(test.int),"empty batch retains feature size",[0,18],empty.shape());
}
def encoding(u:Unit):Unit {
    val game=board.create();val key=search.canonical_key(game);val input=network.input(game);
    test.check(test.double(0.0),"own disc is +1",1.0,cvtDouble(input.get(0,0,3,3)));
    test.check(test.double(0.0),"opponent disc is -1",-1.0,cvtDouble(input.get(0,0,3,4)));
    test.check(test.double(0.0),"empty is zero",0.0,cvtDouble(input.get(0,0,0,0)));
    val other=search.snapshot(game);other.turn=2;
    for(i in 0:64) { if(other.cells[i]!=0) { other.cells[i]=3-other.cells[i]; } }
    test.check(test.string,"canonical key ignores absolute colour",key,search.canonical_key(other));
    other.cells[0]=1;test.check(test.int,"snapshot independent",0,game.cells[0]);
}
def masked(u:Unit):Unit {
    var calls=0;
    def predict(game:board.Game):network.Evaluation {
        calls+=1;val policy=new Array[Double](65,0.0);policy[0]=999.0;policy[64]=999.0;
        return network.Evaluation(policy,-0.25);
    }
    val game=board.create();val tree=search.create(predict,game,1.0);
    search.step(tree);
    test.check(test.int,"one initial prediction",1,calls);
    test.check(test.int,"initial expansion has no edge visit",0,tree.root.total);
    for(i in 0:65) {
        var expected=0.0;if(i==20 or i==29 or i==34 or i==43) { expected=0.25; }
        test.check(test.double(0.0),"illegal masked; zero legal mass uniform",expected,tree.root.prior[i]);
    }
    search.step(tree);
    test.check(test.int,"first row-major tie",20,search.action(tree));
    test.check(test.int,"one edge visit after two simulations",1,tree.root.visits[20]);
    test.check(test.double(0.0),"child value negated for parent",0.25,tree.root.q[20]);
    test.check(test.int,"caller turn unchanged",1,game.turn);
    test.check(test.int,"caller square unchanged",0,game.cells[20]);
}
def explicit_pass(u:Unit):Unit {
    val cells=new Array[Int](64,1);cells[0]=0;cells[7]=0;cells[1]=2;cells[6]=2;
    val game=board.Game(cells,2,false,0,0,-1,0);var calls=0;
    def predict(position:board.Game):network.Evaluation {
        calls+=1;var value=-0.75;if(position.turn==1) { value=0.75; }
        return network.Evaluation(new Array[Double](65,1.0),value);
    }
    val tree=search.run(predict,game,2,1.0);
    test.check(test.int,"forced pass action",64,search.action(tree));
    test.check(test.double(0.0),"only pass is legal",1.0,tree.root.prior[64]);
    test.check(test.int,"pass evaluates opponent",2,calls);
    test.check(test.double(0.0),"pass changes value perspective",-0.75,tree.root.q[64]);
    test.check(test.int,"explicit pass leaves source turn",2,game.turn);
    game.turn=1;
    val winning=search.run(predict,game,24,1.0);
    test.check_true("forced win backed up through pass",winning.root.q[search.action(winning)]>0.0);
}
def terminal(u:Unit):Unit {
    var calls=0;
    def predict(game:board.Game):network.Evaluation { calls+=1;return network.Evaluation(new Array[Double](65,1.0),0.9); }
    val cells=new Array[Int](64,1);for(i in 32:64) { cells[i]=2; }
    val game=board.Game(cells,1,false,0,0,-1,0);
    val tree=search.run(predict,game,5,1.0);
    test.check_true("blocked both sides is terminal",tree.root.terminal);
    test.check(test.double(0.0),"draw value is zero",0.0,tree.root.outcome);
    test.check(test.int,"terminal board does not call model",0,calls);
    test.check(test.int,"terminal has no action",-1,search.action(tree));
}

test.run("othello inference",[test.group("CPU",[
    test.test_case("functional inference operators",operators),test.test_case("canonical board encoding",encoding),
    test.test_case("legal policy mask and value signs",masked),test.test_case("explicit MCTS passes",explicit_pass),
    test.test_case("terminal draws bypass inference",terminal)
])]);
