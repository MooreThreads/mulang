module othello.parallel;

# Root-parallel CPU evaluation. A small pool of tasks borrows the read-only host
# weights through spawn_shared, evaluates disjoint root moves, and returns the
# best move/value for its subset. The UI can poll the job without blocking.

import std.task as task;
import othello.board as board;
import othello.network as network;

type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

export record Job {
    tasks : Array[T],
    done : Array[Bool],
    best : Array[Int],
    values : Array[Int],
    var remaining : Int,
    var closed : Bool
}

export def empty() : Job {
    return Job(new Array[T](0, task.Task[task.Payload, task.Payload](id = 0)), new Array[Bool](0, false),
               new Array[Int](0, 0), new Array[Int](0, 0), 0, true);
}

def encode_game(game : board.Game) : Array[Int] {
    val cells = new Array[Int](70, 0);
    for (i in 0:64) { cells[i] = game.cells[i]; }
    cells[64] = game.turn;
    if (game.finished) { cells[65] = 1; }
    cells[66] = game.winner;
    cells[67] = game.passed;
    cells[68] = game.last_move;
    cells[69] = game.moves;
    return cells;
}

def capture_length(cells : Array[Int], row : Int, col : Int, dr : Int, dc : Int, player : Int) : Int {
    var r = row + dr; var c = col + dc; var count = 0;
    while (0 <= r and r < 8 and 0 <= c and c < 8) {
        val value = cells[r * 8 + c];
        if (value == 3 - player) { count += 1; }
        else {
            if (value == player) { return count; }
            return 0;
        }
        r += dr; c += dc;
    }
    return 0;
}

def apply_move(cells : Array[Int], player : Int, move : Int) : Array[Int] {
    val out = new Array[Int](64, 0);
    for (i in 0:64) { out[i] = cells[i]; }
    if (move < 64) {
        val row = move / 8; val col = move % 8;
        for (dr in -1:2) {
            for (dc in -1:2) {
                val length = capture_length(cells, row, col, dr, dc, player);
                for (step in 1:length + 1) { out[(row + dr * step) * 8 + col + dc * step] = player; }
            }
        }
        out[move] = player;
    }
    return out;
}

def worker(ctx : C, weights : network.Weights) : Unit {
    var running = true;
    while (running) {
        val message = task.receive(ctx);
        if (message.kind != 0) {
            running = false;
        } else {
            val encoded = message.value.left;
            val cells = new Array[Int](64, 0);
            for (i in 0:64) { cells[i] = encoded[i]; }
            val turn = encoded[64];
            val moves = message.value.right;
            var best = -1;
            var best_score = -2147483647;
            for (i in 0:moves.length()) {
                val move = moves[i];
                val child = apply_move(cells, turn, move);
                val evaluation = network.predict_cells(weights, child, 3 - turn);
                val score = -cvtInt(evaluation.value * 1000000.0);
                if (score > best_score) { best_score = score; best = move; }
            }
            val result = new Array[Int](2, 0);
            result[0] = best;
            result[1] = best_score;
            val emitted = task.emit(ctx, task.Payload(left = result, right = [0]));
        }
    }
}

def legal_moves(game : board.Game) : Array[Int] {
    val moves = new Array[Int](65, 0);
    var count = 0;
    for (i in 0:64) {
        if (board.legal(game, i / 8, i % 8, game.turn)) { moves[count] = i; count += 1; }
    }
    if (count == 0) {
        if (board.first_move(game, 3 - game.turn) >= 0) { moves[0] = 64; count = 1; }
    }
    val result = new Array[Int](count, 0);
    for (i in 0:count) { result[i] = moves[i]; }
    return result;
}

export def start(weights : network.Weights, game : board.Game, count : Int) : Job {
    val moves = legal_moves(game);
    if (count < 1 or moves.length() == 0) { return empty(); }
    var workers = count;
    if (workers > 8) { workers = 8; }
    val tasks = new Array[T](workers, task.Task[task.Payload, task.Payload](id = 0));
    val done = new Array[Bool](workers, false);
    val best = new Array[Int](workers, -1);
    val values = new Array[Int](workers, -2147483647);
    var started = 0;
    for (w in 0:workers) {
        val assigned_full = new Array[Int](moves.length(), 0);
        var assigned_count = 0;
        for (i in 0:moves.length()) {
            if (i % workers == w) { assigned_full[assigned_count] = moves[i]; assigned_count += 1; }
        }
        val assigned = new Array[Int](assigned_count, 0);
        for (i in 0:assigned_count) { assigned[i] = assigned_full[i]; }
        val started_task = task.spawn_shared(worker, weights);
        tasks[w] = started_task;
        val payload = task.Payload(left = encode_game(game), right = assigned);
        val sent = task.send(started_task, payload);
        if (sent) { started += 1; } else { done[w] = true; }
    }
    return Job(tasks, done, best, values, started, false);
}

def cleanup(job : Job) : Unit {
    if (job.closed) { return unit; }
    for (w in 0:job.tasks.length()) {
        task.close_input(job.tasks[w]);
    }
    for (w in 0:job.tasks.length()) {
        val status = task.join(job.tasks[w]);
    }
    job.closed = true;
}

export def cancel(job : Job) : Unit {
    if (job.closed) { return unit; }
    for (w in 0:job.tasks.length()) { task.cancel(job.tasks[w]); }
    cleanup(job);
}

def choose(job : Job) : Int {
    var best = -1;
    var best_value = -2147483647;
    for (w in 0:job.tasks.length()) {
        if (job.best[w] >= 0 and job.values[w] > best_value) {
            best_value = job.values[w];
            best = job.best[w];
        }
    }
    return best;
}

export def poll(job : Job) : Int {
    if (job.closed) { return choose(job); }
    for (w in 0:job.tasks.length()) {
        if (not job.done[w]) {
            val message = task.try_recv(job.tasks[w]);
            if (message.kind == 0) {
                job.done[w] = true;
                job.best[w] = message.value.left[0];
                job.values[w] = message.value.left[1];
                job.remaining = job.remaining - 1;
            }
            if (message.kind == 2 or message.kind == 3) {
                job.done[w] = true;
                job.remaining = job.remaining - 1;
            }
        }
    }
    if (job.remaining > 0) { return -1; }
    cleanup(job);
    return choose(job);
}
