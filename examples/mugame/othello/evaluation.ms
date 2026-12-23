module othello.evaluation;
import std.tensor as tensor;
from std.tensor import F32;
import othello.board as board;

export record Evaluation { policy:Array[Double], value:Double }
export def input(game:board.Game):Tensor[F32,1,1,8,8] {
    val values=new Array[Float](64,0.0f);
    for(i in 0:64) {
        if(game.cells[i]==game.turn) { values[i]=1.0f; }
        if(game.cells[i]==3-game.turn) { values[i]=-1.0f; }
    }
    return tensor.from_array[F32,1,1,8,8](values);
}
