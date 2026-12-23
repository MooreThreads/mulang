import othello.board as board;
import std.test as test;

def position(cells : Array[Int], turn : Int) : board.Game {
    return board.Game(cells, turn, false, 0, 0, -1, 0);
}
def empty() : board.Game {
    return position(new Array[Int](64, board.EMPTY), board.HUMAN);
}
def snapshot(game : board.Game) : Array[Int] {
    val values = new Array[Int](64, 0);
    for (i in 0:64) { values[i] = game.cells[i]; }
    return values;
}

def opening(u : Unit) : Unit {
    val game = board.create();
    test.check(test.int, "human starts", board.HUMAN, game.turn);
    test.check(test.int, "black count", 2, board.count(game, board.HUMAN));
    test.check(test.int, "white count", 2, board.count(game, board.COMPUTER));
    test.check(test.int, "empty count", 60, board.count(game, board.EMPTY));
    test.check(test.int, "original opening orientation", board.HUMAN, game.cells[3 * 8 + 3]);
    var legal_count = 0;
    for (i in 0:64) {
        val expected = i == 20 or i == 29 or i == 34 or i == 43;
        test.check(test.bool, "opening legal squares", expected, board.legal(game, i / 8, i % 8, board.HUMAN));
        if (expected) { legal_count += 1; }
    }
    test.check(test.int, "four opening choices", 4, legal_count);
    test.check_true("human opening", board.play(game, 2, 4));
    test.check(test.int, "one disc flipped", board.HUMAN, game.cells[3 * 8 + 4]);
    test.check(test.int, "black after move", 4, board.count(game, board.HUMAN));
    test.check(test.int, "white after move", 1, board.count(game, board.COMPUTER));
    test.check(test.int, "computer turn", board.COMPUTER, game.turn);
    test.check(test.int, "last move", 20, game.last_move);
    test.check(test.int, "computer uses first row-major move", 19, board.first_move(game, board.COMPUTER));
    test.check_true("computer plays", board.play_first(game));
    test.check(test.int, "computer square", 19, game.last_move);
    test.check(test.int, "balanced black", 3, board.count(game, board.HUMAN));
    test.check(test.int, "balanced white", 3, board.count(game, board.COMPUTER));
    test.check(test.int, "back to human", board.HUMAN, game.turn);
    test.check(test.int, "move count", 2, game.moves);
    test.check_false("still playing", game.finished);
    val again = board.create();
    game.cells[0] = board.HUMAN;
    test.check(test.int, "new games have independent boards", board.EMPTY, again.cells[0]);
}

def directions(u : Unit) : Unit {
    val all = empty();
    for (dr in -1:2) {
        for (dc in -1:2) {
            if (dr != 0 or dc != 0) {
                val game = empty();
                val neighbor = (3 + dr) * 8 + 3 + dc;
                val closing = (3 + 2 * dr) * 8 + 3 + 2 * dc;
                game.cells[neighbor] = board.COMPUTER;
                test.check_false("unbracketed ray", board.legal(game, 3, 3, board.HUMAN));
                game.cells[closing] = board.HUMAN;
                test.check(test.int, "capture in each direction", 1, board.captures(game, 3, 3, dr, dc, board.HUMAN));
                test.check_true("bracketed ray is legal", board.legal(game, 3, 3, board.HUMAN));
                test.check_true("play directional capture", board.play(game, 3, 3));
                test.check(test.int, "directional flip", board.HUMAN, game.cells[neighbor]);
                all.cells[neighbor] = board.COMPUTER;
                all.cells[closing] = board.HUMAN;
            }
        }
    }
    test.check(test.int, "zero direction is ignored", 0, board.captures(all, 3, 3, 0, 0, board.HUMAN));
    test.check_true("flip all eight directions at once", board.play(all, 3, 3));
    test.check(test.int, "all captured", 0, board.count(all, board.COMPUTER));
    test.check(test.int, "eight anchors plus eight flips plus new disc", 17, board.count(all, board.HUMAN));
    val edge = empty();
    for (col in 1:7) { edge.cells[col] = board.COMPUTER; }
    test.check_false("edge without closing disc", board.legal(edge, 0, 0, board.HUMAN));
    edge.cells[7] = board.HUMAN;
    test.check(test.int, "six-disc capture", 6, board.captures(edge, 0, 0, 0, 1, board.HUMAN));
    test.check_true("corner capture", board.play(edge, 0, 0));
    test.check(test.int, "complete edge flipped", 8, board.count(edge, board.HUMAN));
}

def rejected_moves(u : Unit) : Unit {
    val game = board.create();
    val before = snapshot(game);
    for (row in -1:9) {
        test.check_false("left outside board", board.play(game, row, -1));
        test.check_false("right outside board", board.play(game, row, 8));
        test.check_false("above board", board.play(game, -1, row));
        test.check_false("below board", board.play(game, 8, row));
    }
    test.check_false("occupied square", board.play(game, 3, 3));
    test.check_false("no capture", board.play(game, 0, 0));
    test.check_false("invalid player", board.legal(game, 2, 4, 0));
    test.check(test.array(test.int), "rejected moves leave board unchanged", before, game.cells);
    test.check(test.int, "turn unchanged", board.HUMAN, game.turn);
    test.check(test.int, "move count unchanged", 0, game.moves);
    test.check(test.int, "last move unchanged", -1, game.last_move);
}

def passes(u : Unit) : Unit {
    for (player in 1:3) {
        val cells = new Array[Int](64, player);
        cells[0] = board.EMPTY;
        cells[7] = board.EMPTY;
        cells[1] = 3 - player;
        cells[6] = 3 - player;
        val game = position(cells, player);
        test.check_true("move forcing a pass", board.play(game, 0, 0));
        test.check_false("pass is not game over", game.finished);
        test.check(test.int, "opponent was skipped", 3 - player, game.passed);
        test.check(test.int, "same player moves again", player, game.turn);
        test.check_true("second move", board.play(game, 0, 7));
        test.check_true("both players now blocked", game.finished);
        test.check(test.int, "winner after pass", player, game.winner);
        test.check(test.int, "all discs counted", 64, board.count(game, player));
    }
}

def endings(u : Unit) : Unit {
    val cells = new Array[Int](64, board.HUMAN);
    cells[0] = board.EMPTY;
    val early = position(cells, board.COMPUTER);
    board.settle(early);
    test.check_true("both blocked before full board", early.finished);
    test.check(test.int, "black wins on count", board.HUMAN, early.winner);
    test.check(test.int, "one unfilled square", 1, board.count(early, board.EMPTY));
    test.check(test.int, "terminal turn", 0, early.turn);
    val before = snapshot(early);
    test.check_false("terminal click ignored", board.play(early, 0, 0));
    test.check_false("terminal computer ignored", board.play_first(early));
    test.check(test.array(test.int), "terminal board unchanged", before, early.cells);
    val tied = new Array[Int](64, board.HUMAN);
    for (i in 32:64) { tied[i] = board.COMPUTER; }
    val draw = position(tied, board.HUMAN);
    board.settle(draw);
    test.check_true("full board ends", draw.finished);
    test.check(test.int, "draw is explicit", board.DRAW, draw.winner);
}

def hit_testing(u : Unit) : Unit {
    test.check(test.int, "first cell", 0, board.square_at(40, 116, 40, 116, 90));
    test.check(test.int, "last cell", 63, board.square_at(759, 835, 40, 116, 90));
    test.check(test.int, "one pixel left of board", -1, board.square_at(39, 116, 40, 116, 90));
    test.check(test.int, "one pixel above board", -1, board.square_at(40, 115, 40, 116, 90));
    test.check(test.int, "right boundary excluded", -1, board.square_at(760, 116, 40, 116, 90));
    test.check(test.int, "bottom boundary excluded", -1, board.square_at(40, 836, 40, 116, 90));
    test.check(test.int, "title ignored", -1, board.square_at(200, 30, 40, 116, 90));
    test.check(test.int, "footer ignored", -1, board.square_at(200, 880, 40, 116, 90));
    test.check(test.int, "invalid cell size", -1, board.square_at(40, 116, 40, 116, 0));
    test.check(test.int, "cell boundary", 1, board.square_at(130, 116, 40, 116, 90));
}

def full_game(u : Unit) : Unit {
    val game = board.create();
    while (not game.finished and game.moves < 60) {
        val player = game.turn;
        val square = board.first_move(game, player);
        test.check_true("normalized turn always has a move", 0 <= square);
        val own = board.count(game, player);
        val opponent = board.count(game, 3 - player);
        val vacant = board.count(game, board.EMPTY);
        var flips = 0;
        for (dr in -1:2) {
            for (dc in -1:2) {
                flips += board.captures(game, square / 8, square % 8, dr, dc, player);
            }
        }
        test.check_true("legal move captures something", 0 < flips);
        test.check_true("play deterministic complete game", board.play_first(game));
        test.check(test.int, "exactly one square filled", vacant - 1, board.count(game, board.EMPTY));
        test.check(test.int, "moving player's flips", own + flips + 1, board.count(game, player));
        test.check(test.int, "opponent's discs removed", opponent - flips, board.count(game, 3 - player));
    }
    test.check_true("game terminates within 60 moves", game.finished);
    test.check(test.int, "no black moves at end", -1, board.first_move(game, board.HUMAN));
    test.check(test.int, "no white moves at end", -1, board.first_move(game, board.COMPUTER));
    test.check(test.int, "one disc added per move", game.moves + 4, 64 - board.count(game, board.EMPTY));
    test.check(test.int, "row-major match fills the board", 60, game.moves);
    test.check(test.int, "reference black score", 40, board.count(game, board.HUMAN));
    test.check(test.int, "reference white score", 24, board.count(game, board.COMPUTER));
    test.check(test.int, "reference winner", board.HUMAN, game.winner);
}

test.run("othello", [test.group("rules", [
    test.test_case("original opening and computer move", opening),
    test.test_case("eight-direction and edge captures", directions),
    test.test_case("invalid moves are unchanged", rejected_moves),
    test.test_case("automatic passes for either player", passes),
    test.test_case("wins draws and early termination", endings),
    test.test_case("mouse coordinates and padding", hit_testing),
    test.test_case("complete deterministic game", full_game)
])]);
