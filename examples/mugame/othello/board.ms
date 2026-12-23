module othello.board;

# Pure game rules: no graphics runtime or Python dependencies.
export val SIZE : Int = 8;
export val EMPTY : Int = 0;
export val HUMAN : Int = 1;
export val COMPUTER : Int = 2;
export val DRAW : Int = 3;

export record Game {
    cells : Array[Int],
    var turn : Int,
    var finished : Bool,
    var winner : Int,
    var passed : Int,
    var last_move : Int,
    var moves : Int
}

export def create() : Game {
    val cells = new Array[Int](SIZE * SIZE, EMPTY);
    # Keep the starting orientation of the original Mulang example.
    cells[3 * SIZE + 3] = HUMAN;
    cells[3 * SIZE + 4] = COMPUTER;
    cells[4 * SIZE + 3] = COMPUTER;
    cells[4 * SIZE + 4] = HUMAN;
    return Game(cells, HUMAN, false, 0, 0, -1, 0);
}

export def inside(row : Int, col : Int) : Bool {
    return 0 <= row and row < SIZE and 0 <= col and col < SIZE;
}

# A direction captures only when at least one opponent disc is bracketed by
# the moving player's disc; reaching the edge or an empty cell captures none.
export def captures(game : Game, row : Int, col : Int, dr : Int, dc : Int, player : Int) : Int {
    if (not inside(row, col) or (player != HUMAN and player != COMPUTER)
        or dr < -1 or 1 < dr or dc < -1 or 1 < dc or (dr == 0 and dc == 0)) {
        return 0;
    }
    var r = row + dr;
    var c = col + dc;
    var count = 0;
    while (inside(r, c)) {
        val value = game.cells[r * SIZE + c];
        if (value == 3 - player) {
            count += 1;
        } else {
            if (value == player) { return count; }
            return 0;
        }
        r += dr;
        c += dc;
    }
    return 0;
}

export def legal(game : Game, row : Int, col : Int, player : Int) : Bool {
    if (not inside(row, col)) { return false; }
    if (game.cells[row * SIZE + col] != EMPTY) { return false; }
    for (dr in -1:2) {
        for (dc in -1:2) {
            if (0 < captures(game, row, col, dr, dc, player)) { return true; }
        }
    }
    return false;
}

export def first_move(game : Game, player : Int) : Int {
    for (index in 0:SIZE * SIZE) {
        if (legal(game, index / SIZE, index % SIZE, player)) { return index; }
    }
    return -1;
}

export def count(game : Game, player : Int) : Int {
    var total = 0;
    for (index in 0:SIZE * SIZE) {
        if (game.cells[index] == player) { total += 1; }
    }
    return total;
}

# Normalize a turn after a move. A pass is automatic; the game ends only when
# neither player can move, including terminal boards with empty squares.
export def settle(game : Game) : Unit {
    if (game.finished or 0 <= first_move(game, game.turn)) { return unit; }
    val other = 3 - game.turn;
    if (0 <= first_move(game, other)) {
        game.passed = game.turn;
        game.turn = other;
        return unit;
    }
    game.finished = true;
    game.turn = 0;
    val black = count(game, HUMAN);
    val white = count(game, COMPUTER);
    game.winner = DRAW;
    if (white < black) { game.winner = HUMAN; }
    if (black < white) { game.winner = COMPUTER; }
}

# Search uses one player switch per edge; forced passes remain separate edges.
export def play_unsettled(game : Game, row : Int, col : Int) : Bool {
    if (game.finished or not legal(game, row, col, game.turn)) { return false; }
    val player = game.turn;
    for (dr in -1:2) {
        for (dc in -1:2) {
            val length = captures(game, row, col, dr, dc, player);
            for (step in 1:length + 1) {
                game.cells[(row + dr * step) * SIZE + col + dc * step] = player;
            }
        }
    }
    game.cells[row * SIZE + col] = player;
    game.last_move = row * SIZE + col;
    game.moves += 1;
    game.passed = 0;
    game.turn = 3 - player;
    return true;
}

export def play(game : Game, row : Int, col : Int) : Bool {
    if (not play_unsettled(game,row,col)) { return false; }
    settle(game);
    return true;
}

# The old computer selected the first legal square in row-major order.
export def play_first(game : Game) : Bool {
    if (game.finished) { return false; }
    val index = first_move(game, game.turn);
    if (index < 0) { settle(game); return false; }
    return play(game, index / SIZE, index % SIZE);
}

# Reject padding before dividing: integer division would otherwise round a
# small negative offset back into the first cell.
export def square_at(x : Int, y : Int, left : Int, top : Int, cell : Int) : Int {
    if (cell <= 0 or x < left or y < top) { return -1; }
    val col = (x - left) / cell;
    val row = (y - top) / cell;
    if (not inside(row, col)) { return -1; }
    return row * SIZE + col;
}
