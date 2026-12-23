# Port of examples/graphics/othello.gs from the former Mulang pygame backend.
# Compile to VM bytecode and use the native SDL3 mugame module:
#   examples/mugame/run.sh othello
#   bin/tau run --manifest-path examples/mugame/tau.toml --bin othello
# Headless full-game validation:
#   SDL_VIDEODRIVER=dummy GAME_AUTOPLAY=1 GAME_SCREENSHOT=/tmp/othello.png \
#       examples/mugame/run.sh othello

import othello.board as board;
import othello.network as network;
import othello.evaluation as evaluation;
import othello.search as search;
import othello.util as util;
import std.fs as fs;
import std.tensor as tensor;
import std.io as io;
import mugame.display as display;
import mugame.draw as draw;
import mugame.event as event;
import mugame.font as font;
import mugame.key as key;
import mugame.image as image;
import mugame.mouse as mouse;
import mugame.time as time;
import std.process as process;
import std.string as str;
from mugame.color import rgb, rgba;
from mugame.surface import Surface;
import othello.startup as startup;
import othello.profiling as profiling;
import othello.parallel as parallel;

val WIDTH : Int = 800;
val HEIGHT : Int = 900;
val LEFT : Int = 40;
val TOP : Int = 116;
val CELL : Int = 90;
val BOARD_SIZE : Int = CELL * board.SIZE;
val RADIUS : Int = 36;
val COMPUTER_DELAY : Int = 1000;

def frame_limit() : Int {
    val text = process.environment("GAME_FRAMES");
    var value = 0;
    for (i in 0:str.length(text)) {
        val digit = str.byte_at(text, i) - 48;
        if (digit < 0 or 9 < digit or 214748364 < value or (value == 214748364 and 7 < digit)) {
            return 0;
        }
        value = value * 10 + digit;
    }
    return value;
}

def human_click(game : board.Game, x : Int, y : Int) : Bool {
    if (game.finished or game.turn != board.HUMAN) { return false; }
    val square = board.square_at(x, y, LEFT, TOP, CELL);
    if (square < 0) { return false; }
    return board.play(game, square / board.SIZE, square % board.SIZE);
}

def status(game : board.Game) : String {
    if (game.finished) {
        if (game.winner == board.HUMAN) { return "YOU WIN"; }
        if (game.winner == board.COMPUTER) { return "COMPUTER WINS"; }
        return "DRAW";
    }
    if (game.passed == board.HUMAN) { return "No move for you - computer plays again"; }
    if (game.passed == board.COMPUTER) { return "Computer passes - your turn"; }
    if (game.turn == board.COMPUTER) { return "Computer is thinking..."; }
    return "Your turn - click a highlighted square";
}

# Board and disc graphics use mugame directly; no HiScreen, Python, or generated
# pygame calls remain. The offscreen board is redrawn only after state changes.
def paint(target : Surface, game : board.Game) : Unit {
    draw.fill(target, rgb(28, 76, 60));
    for (row in 0:board.SIZE) {
        for (col in 0:board.SIZE) {
            if ((row + col) % 2 == 0) {
                draw.fill_rect(target, rgb(31, 83, 65), col * CELL, row * CELL, CELL, CELL);
            }
        }
    }
    for (line in 0:board.SIZE + 1) {
        draw.line(target, rgb(14, 46, 36), line * CELL, 0, line * CELL, BOARD_SIZE, 2);
        draw.line(target, rgb(14, 46, 36), 0, line * CELL, BOARD_SIZE, line * CELL, 2);
    }
    for (row in 0:board.SIZE) {
        for (col in 0:board.SIZE) {
            val square = row * board.SIZE + col;
            val x = col * CELL + CELL / 2;
            val y = row * CELL + CELL / 2;
            val disc = game.cells[square];
            if (disc == board.EMPTY) {
                if (not game.finished and game.turn == board.HUMAN and board.legal(game, row, col, board.HUMAN)) {
                    draw.circle(target, rgba(199, 220, 168, 125), x, y, 8, 0);
                }
            } else {
                draw.circle(target, rgba(0, 0, 0, 70), x + 2, y + 4, RADIUS + 1, 0);
                if (disc == board.HUMAN) {
                    draw.circle(target, rgb(20, 25, 25), x, y, RADIUS, 0);
                    draw.circle(target, rgb(59, 67, 65), x, y, RADIUS, 2);
                } else {
                    draw.circle(target, rgb(237, 235, 222), x, y, RADIUS, 0);
                    draw.circle(target, rgb(255, 253, 241), x - 8, y - 10, 8, 0);
                }
                if (square == game.last_move) {
                    draw.circle(target, rgb(225, 185, 92), x, y, RADIUS - 7, 2);
                }
            }
        }
    }
}

# Load the optional pretrained model once. Missing explicit paths fail at load.
def no_prediction(game:board.Game):evaluation.Evaluation { return evaluation.Evaluation(new Array[Double](65,0.0),0.0); }
var model_path=process.environment("OTHELLO_MODEL");
if(model_path=="") {
    val home=process.environment("MULANG_HOME");
    if(home!="" and fs.exists(home+"/build/othello/alphazero.pt")) { model_path=home+"/build/othello/alphazero.pt"; }
    else { if(fs.exists("build/othello/alphazero.pt")) { model_path="build/othello/alphazero.pt"; } }
}
val learned=model_path!="";
var predictor:board.Game -> evaluation.Evaluation=no_prediction;
var actual_device=tensor.cpu();
var release_model:Unit->Unit=$ignored:Unit=>unit;
# Host weights are read-only and shared with CPU worker tasks. The provider is
# only called when OTHELLO_TASKS enables the parallel path and a learned model
# exists.
var weight_provider:Unit->network.Weights=$ignored:Unit=>network.load_weights("");
var task_job=parallel.empty();
var task_active=false;
var simulations=50;
val requested=process.environment("OTHELLO_SIMULATIONS");
if(requested!="") { simulations=util.natural(requested,10000); }
if(simulations<1) { util.fail("OTHELLO_SIMULATIONS must be positive"); }
var task_count=0;
val requested_tasks=process.environment("OTHELLO_TASKS");
if(requested_tasks!="") { task_count=util.natural(requested_tasks,8); }
val limit = frame_limit();
val autoplay = process.environment("GAME_AUTOPLAY") == "1";

val startup_watch=profiling.start("startup");
display.init();
val screen = display.set_mode(WIDTH, HEIGHT);
display.set_caption("mugame Othello - you play black");
val face = font.default_font(20);
val title_face = font.default_font(28);
profiling.mark(startup_watch,"window_and_fonts_ready");
if(learned) {
    # Open and paint the window before probing devices, loading weights or warming up.
    io.write_error("Loading Othello weights in background...\n");
    val job=tensor.load_bg(model_path);
    profiling.mark(startup_watch,"background_job_started");
    val configured=network.configured_device();
    # Existing frame-limited and self-play runs confirm automatically, while
    # still pumping events and displaying background loading progress.
    val selection=startup.choose(screen,face,title_face,configured,job,autoplay or limit>0);
    # This interval includes the user's menu wait; it is not pure loading time.
    profiling.mark(startup_watch,"menu_confirmed_and_checkpoint_ready");
    if(not selection.running) {
        tensor.load_release(job);
        font.destroy(face);font.destroy(title_face);display.quit();
        if(selection.error!="") { process.exit(1); }
        process.exit(0);
    }
    startup.show(screen,face,title_face,"Preparing model weights...","Using the checkpoint loaded by the background worker","",2);
    val state=tensor.load_result(job);
    profiling.mark(startup_watch,"collect_state_dict");
    val weights=network.weights_from_state(state);
    weight_provider=$ignored:Unit=>weights;
    profiling.mark(startup_watch,"bind_host_weights");
    val model=network.prepare_on(selection.device,weights);actual_device=model.device;
    profiling.mark(startup_watch,"prepare_device_model");
    val device_name=network.device_label(actual_device);
    startup.show(screen,face,title_face,"Preparing "+device_name+" inference...","Warming up the selected inference device","",3);
    io.write_error("Preparing "+device_name+" AI...\n");
    network.predict(model,board.create());
    profiling.mark(startup_watch,"first_prediction_complete");
    predictor=$position:board.Game=>network.predict(model,position);
    release_model=$ignored:Unit=>network.release(model);
    display.set_caption("mugame Othello - AlphaZero "+device_name+" - you play black");
    print("Othello AI: AlphaZero %s, %d simulations"%(device_name,simulations));
}
if(not learned) { print("Othello AI: first legal move (import weights to enable AlphaZero)"); }
val hint = font.render(face, "Left click: move   |   R: new game   |   Esc: quit", rgb(172, 186, 179));
val title = font.render(title_face, "OTHELLO", rgb(240, 236, 220));
val grid = image.create(BOARD_SIZE, BOARD_SIZE);
var score_text = font.render(face, "", rgb(240, 236, 220));
var status_text = font.render(face, "", rgb(225, 185, 92));

var game = board.create();
var thinking=false;
var brain=search.create(predictor,game,1.0);
var dirty = true;
var computer_due = -1;
var announced = false;
var running = true;
var frames = 0;
val screenshot = process.environment("GAME_SCREENSHOT");
# Optional self-play drives both sides through the normal move code. It ends
# at the result screen and is useful with the dummy SDL driver in CI.
var delay = COMPUTER_DELAY;
var fps = 60;
if (autoplay) { delay = 0; fps = 1000; }
val clock = time.clock(fps);

while (running) {
    val events = event.get();
    for (i in 0:events.length()) {
        val value = events[i];
        if (event.is_quit(value) or event.is_key(value, key.K_ESCAPE)) { running = false; }
        if (event.is_key(value, key.K_R) and not value.repeat) {
            if(task_active) { parallel.cancel(task_job); task_active=false; task_job=parallel.empty(); }
            game = board.create();
            computer_due = -1;
            thinking=false;
            announced = false;
            dirty = true;
        }
        if (event.is_mouse_button(value, 1)) {
            if (human_click(game, value.x, value.y)) { dirty = true; }
        }
    }

    if (running and autoplay and not game.finished and game.turn == board.HUMAN) {
        val square = board.first_move(game, board.HUMAN);
        if (0 <= square) {
            if (human_click(game, LEFT + (square % board.SIZE) * CELL + CELL / 2,
                            TOP + (square / board.SIZE) * CELL + CELL / 2)) { dirty = true; }
        }
    }
    if (running and not game.finished and game.turn == board.COMPUTER) {
        val now = time.get_ticks();
        if (computer_due < 0) { computer_due = now + delay; }
        if(learned) {
            if(task_count>1) {
                if(not task_active) {
                    task_job=parallel.start(weight_provider(unit),game,task_count);
                    task_active=true;thinking=true;
                }
                val action=parallel.poll(task_job);
                var handled=false;
                if(action>=0 and computer_due<=now) {
                    if(action<64) { board.play(game,action/8,action%8); }
                    else { board.settle(game); }
                    print("AlphaZero parallel move: %d, tasks=%d"%(action,task_count));
                    task_active=false;thinking=false;computer_due=-1;dirty=true;
                    task_job=parallel.empty();
                    handled=true;
                }
                if(not handled and action<0 and task_job.closed and computer_due<=now) {
                    # No legal root move or all workers failed; settle through the
                    # ordinary pass path instead of leaving the turn pending.
                    board.settle(game);
                    print("AlphaZero parallel move: no candidate, tasks=%d"%(task_count,));
                    task_active=false;thinking=false;computer_due=-1;dirty=true;
                    task_job=parallel.empty();
                }
            } else {
                if(not thinking) { brain=search.create(predictor,game,1.0);thinking=true; }
                if(brain.simulations<simulations) { search.step(brain); }
                if(brain.simulations>=simulations and computer_due<=now) {
                    val action=search.action(brain);
                    if(action>=0 and action<64) { board.play(game,action/8,action%8); }
                    else { board.settle(game); }
                    print("AlphaZero move: %d, simulations=%d"%(action,brain.simulations));
                    thinking=false;computer_due=-1;dirty=true;
                }
            }
        } else {
            if (computer_due <= now) {
                board.play_first(game);computer_due=-1;dirty=true;
            }
        }
    } else {
        computer_due = -1;thinking=false;
    }

    if (dirty) {
        paint(grid, game);
        score_text.destroy();
        status_text.destroy();
        score_text = font.render(face, "YOU / BLACK  %d     COMPUTER / WHITE  %d" %
            (board.count(game, board.HUMAN), board.count(game, board.COMPUTER)), rgb(240, 236, 220));
        status_text = font.render(face, status(game), rgb(225, 185, 92));
        dirty = false;
    }
    draw.fill(screen, rgb(16, 26, 23));
    screen.blit(title, LEFT, 20);
    screen.blit(score_text, 270, 26);
    screen.blit(status_text, LEFT, 76);
    draw.rect(screen, rgb(113, 131, 100), LEFT - 3, TOP - 3, BOARD_SIZE + 6, BOARD_SIZE + 6, 2);
    screen.blit(grid, LEFT, TOP);
    if (not game.finished and game.turn == board.HUMAN) {
        val position = mouse.get_pos();
        val square = board.square_at(position.x, position.y, LEFT, TOP, CELL);
        if (0 <= square and board.legal(game, square / board.SIZE, square % board.SIZE, board.HUMAN)) {
            draw.circle(screen, rgba(225, 185, 92, 180),
                LEFT + (square % board.SIZE) * CELL + CELL / 2,
                TOP + (square / board.SIZE) * CELL + CELL / 2, RADIUS, 2);
        }
    }
    screen.blit(hint, WIDTH / 2 - hint.get_width() / 2, HEIGHT - 38);
    display.flip();

    if (game.finished and not announced) {
        print("Othello finished: black=%d white=%d moves=%d - %s" %
            (board.count(game, board.HUMAN), board.count(game, board.COMPUTER), game.moves, status(game)));
        announced = true;
    }
    frames += 1;
    if ((0 < limit and limit <= frames) or (autoplay and game.finished)) { running = false; }
    if (running) { clock.tick(); }
}

if(task_active) { parallel.cancel(task_job); task_active=false; }
if (screenshot != "") { screen.save(screenshot); }
grid.destroy();
score_text.destroy();
status_text.destroy();
hint.destroy();
title.destroy();
font.destroy(face);
font.destroy(title_face);
display.quit();
release_model(unit);
