# Human Resource Machine style programming puzzle game built with mugame.
#
# Run with:
#   examples/mugame/run.sh hrm
# or manually:
#   MULANG_CLASSPATH=stdlib bin/mlc --write-bytecode /tmp/hrm.mlgb examples/mugame/hrm.ms
#   build/vm/mulang-vm /tmp/hrm.mlgb
#
# Headless self-test: run the built-in reference solution of every level and
# exit non-zero if any of them fails:
#   GAME_AUTOPLAY=1 SDL_VIDEODRIVER=dummy examples/mugame/run.sh hrm
# Editor API self-test (insert/delete/label fix/operand wrap/edit lock):
#   GAME_SELFTEST=1 SDL_VIDEODRIVER=dummy examples/mugame/run.sh hrm
#
# Screenshot for manual inspection:
#   GAME_FRAMES=180 GAME_SCREENSHOT=/tmp/hrm.png SDL_VIDEODRIVER=dummy build/vm/mulang-vm /tmp/hrm.mlgb
# Animated demo of one level's reference solution:
#   GAME_LEVEL=5 GAME_DEMO=1 GAME_FRAMES=200 GAME_SCREENSHOT=/tmp/hrm.png ...
#
# Controls:
#   click palette / letter keys  insert an instruction
#   up/down                      select a program line
#   left/right                   change the operand (tile number or jump label)
#   shift+left/right             switch left/right hand (levels 19+)
#   backspace/delete             delete the selected line
#   enter                        run / stop, dismiss result overlay
#   space                        single step
#   V speed, R reset, N/P next/prev level, H help, esc quit
#   tools: SAVE TOOL stores the current program as a tool; CALL runs it and
#   returns when it ends; right-click a tool button to remove it

import mugame.display as display;
import mugame.draw as draw;
import mugame.event as event;
import mugame.font as font;
import mugame.image as image;
import mugame.key as key;
import mugame.time as time;
import std.process as process;
import std.fs as fs;
import std.string as str;
from mugame.color import Color, rgb, rgba, WHITE, RED, GREEN, YELLOW;
from mugame.font import Font;
from mugame.surface import Surface;

# ---------------------------------------------------------------- constants

val WIDTH : Int = 960;
val HEIGHT : Int = 640;
val TOP_H : Int = 46;
val PANEL_X : Int = 600;

val MAX_PROG : Int = 100;
val MAX_IO : Int = 64;
val MAX_TILES : Int = 15;
val STEP_LIMIT : Int = 9999;
val LEVEL_COUNT : Int = 20;
val PREFILL_NONE : Int = 2147483647;
val PROG_ROWS : Int = 13;
val PROG_ROW_H : Int = 22;
val PROG_Y0 : Int = 116;
val STATUS_Y : Int = 408;
val TOOL_Y : Int = 574;
val TOAST_Y : Int = 618;

# dual-hand levels start here (0-based level index)
val DUAL_FROM : Int = 18;
# CALL tools: stored programs, tool space pc base and call stack
val TOOLS_MAX : Int = 3;
val TOOL_PROG_MAX : Int = 60;
val TOOL_BASE : Int = 10000;
val CALL_STACK_MAX : Int = 16;

val OP_INBOX : Int = 0;
val OP_OUTBOX : Int = 1;
val OP_COPYFROM : Int = 2;
val OP_COPYTO : Int = 3;
val OP_ADD : Int = 4;
val OP_SUB : Int = 5;
val OP_BUMPUP : Int = 6;
val OP_BUMPDN : Int = 7;
val OP_JUMP : Int = 8;
val OP_JUMPZ : Int = 9;
val OP_JUMPN : Int = 10;
val OP_CALL : Int = 11;
val OP_COUNT : Int = 11;

val MODE_EDIT : Int = 0;
val MODE_RUN : Int = 1;
val MODE_STEP : Int = 2;
val MODE_DONE : Int = 3;

# floor furniture coordinates
val CARD_W : Int = 44;
val CARD_H : Int = 28;
val CARD_STEP : Int = 52;
val BELT_CARD_Y : Int = 208;
val PICK_X : Int = 78;
val DROP_X : Int = 478;
val INBOX_X : Int = 26;
val OUTBOX_X : Int = 516;
val STATION_IN_X : Int = 108;
val STATION_OUT_X : Int = 492;
val STATION_Y : Int = 224;
val TILE_X0 : Int = 64;
val TILE_Y0 : Int = 488;
val TILE_W : Int = 88;
val TILE_H : Int = 44;
val TILE_STEP_X : Int = 100;
val TILE_STEP_Y : Int = 52;
val WORKER_X : Int = 300;
val WORKER_Y : Int = 320;

# palette grid
val PAL_X0 : Int = 608;
val PAL_Y0 : Int = 430;
val PAL_W : Int = 114;
val PAL_H : Int = 30;
val PAL_STEP_X : Int = 118;
val PAL_STEP_Y : Int = 34;

record Instr {
    op : Int,
    arg : Int
}

record LevelDef {
    title : String,
    brief : String,
    inbox : Array[Int],
    expected : Array[Int],
    tiles : Int,
    prefill : Array[Int],
    allowed : Array[Bool]
}

record Btn {
    x : Int,
    y : Int,
    w : Int,
    h : Int,
    id : Int,
    label : String
}

val LABELS : Array[String] = ["a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m",
                              "n", "o", "p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z"];
val OP_NAMES : Array[String] = ["INBOX", "OUTBOX", "COPYFROM", "COPYTO", "ADD", "SUB",
                                "BUMPUP", "BUMPDN", "JUMP", "JUMPZ", "JUMPN", "CALL"];
val OP_KEYS : Array[String] = ["I", "O", "C", "T", "A", "S", "U", "D", "J", "Z", "M"];
val SPEEDS : Array[Int] = [4, 8, 16, 40, 10000];
val SPEED_NAMES : Array[String] = ["x1", "x2", "x4", "x8", ">>"];

# ---------------------------------------------------------------- language pick

# The bundled default fonts (DejaVu/Liberation/Arial) have no CJK glyphs, so the
# UI language follows the font we manage to load.
var font_path : String = "";
var use_chinese : Bool = false;

def L(zh : String, en : String) : String {
    if (use_chinese) {
        return zh;
    }
    return en;
}

def detect_font() : Unit {
    val from_env = process.environment("MULANG_GAME_FONT");
    if (from_env != "" and fs.exists(from_env)) {
        font_path = from_env;
        use_chinese = true;
        return unit;
    }
    val noto = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc";
    val wqy = "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc";
    if (fs.exists(noto)) {
        font_path = noto;
        use_chinese = true;
        return unit;
    }
    if (fs.exists(wqy)) {
        font_path = wqy;
        use_chinese = true;
        return unit;
    }
    font_path = "";
    use_chinese = false;
    return unit;
}

def parse_int(name : String, fallback : Int) : Int {
    val text = process.environment(name);
    if (text == "") {
        return fallback;
    }
    var value = 0;
    var index = 0;
    var negative = false;
    if (str.length(text) > 0 and str.byte_at(text, 0) == 45) {
        negative = true;
        index = 1;
    }
    while (index < str.length(text)) {
        val code = str.byte_at(text, index);
        if (code < 48 or 57 < code) {
            return fallback;
        }
        value = value * 10 + (code - 48);
        index += 1;
    }
    if (negative) {
        return 0 - value;
    }
    return value;
}

# ---------------------------------------------------------------- level data

def allow_ops(ops : Array[Int]) : Array[Bool] {
    val flags = new Array[Bool](OP_COUNT, false);
    for (i in 0:ops.length()) {
        flags[ops[i]] = true;
    }
    return flags;
}

def no_prefill() : Array[Int] {
    return new Array[Int](MAX_TILES, PREFILL_NONE);
}

def prefill3(a : Int, b : Int, c : Int) : Array[Int] {
    val arr = new Array[Int](MAX_TILES, PREFILL_NONE);
    arr[0] = a;
    arr[1] = b;
    arr[2] = c;
    return arr;
}

def prefill_at(index : Int, value : Int) : Array[Int] {
    val arr = new Array[Int](MAX_TILES, PREFILL_NONE);
    arr[index] = value;
    return arr;
}

def I(op : Int, arg : Int) : Instr {
    return Instr(op, arg);
}

def empty_level() : LevelDef {
    return LevelDef("", "", new Array[Int](1, 0), new Array[Int](1, 0), 0,
                    new Array[Int](1, 0), new Array[Bool](1, false));
}

def build_levels() : Array[LevelDef] {
    val lv = new Array[LevelDef](LEVEL_COUNT, empty_level());
    lv[0] = LevelDef(L("收发室", "Mail Room"),
                     L("把收件槽里的每个数搬到发件槽。", "Move every number from INBOX to OUTBOX."),
                     [4, 8, -3, 7, 2, -1, 9], [4, 8, -3, 7, 2, -1, 9],
                     0, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX]));
    lv[1] = LevelDef(L("繁忙收发室", "Busy Mail Room"),
                     L("数量变多了，用 JUMP 写个循环偷懒吧。", "So much mail. A JUMP loop would help."),
                     [6, -1, 4, 4, 0, 9, -7, 2, 2, 5, -3, 8], [6, -1, 4, 4, 0, 9, -7, 2, 2, 5, -3, 8],
                     0, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_JUMP]));
    lv[2] = LevelDef(L("复印间", "Copy Floor"),
                     L("按 0、1、2 的顺序把地砖上的数搬到发件槽。", "Copy tiles 0, 1, 2 to the outbox in order."),
                     new Array[Int](1, 0), [6, 9, 4],
                     3, prefill3(6, 9, 4), allow_ops([OP_COPYFROM, OP_OUTBOX]));
    lv[3] = LevelDef(L("交换员", "Scrambler Handler"),
                     L("每两个数一组，交换顺序后输出。", "For each pair, output them swapped."),
                     [5, 1, -2, 7, 3, 3, 0, -9, 6, -4], [1, 5, 7, -2, 3, 3, -9, 0, -4, 6],
                     3, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO, OP_JUMP]));
    lv[4] = LevelDef(L("多雨的夏天", "Rainy Summer"),
                     L("每两个数一组，输出它们的和。", "For each pair, output their sum."),
                     [5, 3, -2, 7, 1, 9, 0, 4, -3, -3, 6, 2], [8, 5, 10, 4, -6, 8],
                     3, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO, OP_ADD, OP_JUMP]));
    lv[5] = LevelDef(L("零灭绝者", "Zero Exterminator"),
                     L("跳过所有的 0，其余照搬到发件槽。", "Drop every 0, pass the rest through."),
                     [3, 0, -5, 0, 0, 7, 4, 0, -2, 6, 0, 1], [3, -5, 7, 4, -2, 6, 1],
                     3, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_JUMPZ, OP_JUMP]));
    lv[6] = LevelDef(L("三倍间", "Tripler Room"),
                     L("把每个数乘以 3 后输出。", "Output triple of every number."),
                     [2, 5, -3, 0, 7, 1, -1], [6, 15, -9, 0, 21, 3, -3],
                     3, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO, OP_ADD, OP_JUMP]));
    lv[7] = LevelDef(L("差值收割间", "Sub Harvester"),
                     L("每两个数一组，输出第一个减第二个的差。", "For each pair, output first minus second."),
                     [9, 4, 2, 7, -3, -3, 5, -1, 8, 8, 0, 6], [5, -5, 0, 6, 0, -6],
                     3, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO, OP_SUB, OP_JUMP]));
    lv[8] = LevelDef(L("最大化间", "Maximization Room"),
                     L("每两个数一组，输出较大的那个。", "For each pair, output the larger one."),
                     [4, 9, -6, -2, 5, 5, 0, -8, 7, -7, 3, 3], [9, -2, 5, 0, 7, 3],
                     3, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO,
                                                  OP_ADD, OP_SUB, OP_BUMPUP, OP_BUMPDN,
                                                  OP_JUMP, OP_JUMPZ, OP_JUMPN]));
    lv[9] = LevelDef(L("绝对值间", "Absolute Positivity"),
                     L("输出每个数的绝对值。地砖 1 已放好 0。", "Output the absolute value of each number. Tile 1 holds a 0."),
                     [-4, 7, -2, 0, 9, -8, 3], [4, 7, 2, 0, 9, 8, 3],
                     2, prefill_at(1, 0), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO,
                                                     OP_ADD, OP_SUB, OP_JUMP, OP_JUMPZ, OP_JUMPN]));
    lv[10] = LevelDef(L("正数俱乐部", "Exclusive Lounge"),
                      L("只把正数放进发件槽，负数和 0 都跳过。", "Pass only positive numbers; skip the rest."),
                      [-3, 5, 0, 7, -1, 4, 0, -2, 9, 0, 6, -5], [5, 7, 4, 9, 6],
                      3, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_JUMPZ, OP_JUMPN, OP_JUMP]));
    lv[11] = LevelDef(L("八倍间", "Octoplier Suite"),
                      L("把每个数乘以 8 后输出。", "Output eight times every number."),
                      [1, -2, 3, 5, 0, -7], [8, -16, 24, 40, 0, -56],
                      3, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO, OP_ADD, OP_JUMP]));
    lv[12] = LevelDef(L("相等间", "Equalization Room"),
                      L("每两个数一组：相等就输出其中一个，否则不输出。", "For each pair, output it once if the two are equal."),
                      [4, 4, -2, 3, 7, 7, 0, 0, 5, -5, 8, 8, 1, 2], [4, 7, 0, 8],
                      3, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO,
                                                   OP_ADD, OP_SUB, OP_JUMP, OP_JUMPZ, OP_JUMPN]));
    lv[13] = LevelDef(L("倒计时间", "Countdown Room"),
                      L("对每个数 n 依次输出 n..1；n 为 0 则不输出。", "For each n output n..1; nothing when n is 0."),
                      [5, 2, 0, 3], [5, 4, 3, 2, 1, 2, 1, 3, 2, 1],
                      3, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO,
                                                   OP_ADD, OP_SUB, OP_BUMPUP, OP_BUMPDN,
                                                   OP_JUMP, OP_JUMPZ, OP_JUMPN]));
    lv[14] = LevelDef(L("乘法间", "Multiplication Workshop"),
                      L("每两个数一组，输出它们的乘积。", "For each pair, output their product."),
                      [3, 4, -2, 3, 5, 0, 0, 7, 3, 3], [12, -6, 0, 0, 9],
                      3, prefill_at(2, 0), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO,
                                                      OP_ADD, OP_SUB, OP_BUMPUP, OP_BUMPDN,
                                                      OP_JUMP, OP_JUMPZ, OP_JUMPN]));
    lv[15] = LevelDef(L("累计间", "Cumulative Bulk Mail"),
                      L("输出累计和：每读入一个数就输出总和。地砖 0 已放好 0。", "Output the running total after each number. Tile 0 holds a 0."),
                      [3, -1, 4, 0, 2], [3, 2, 6, 6, 8],
                      2, prefill_at(0, 0), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO,
                                                      OP_ADD, OP_SUB, OP_JUMP, OP_JUMPZ, OP_JUMPN]));
    lv[16] = LevelDef(L("四十倍间", "Tetracontiplier"),
                      L("把每个数乘以 40 后输出。", "Output forty times every number."),
                      [2, -1, 3, 0, 5], [80, -40, 120, 0, 200],
                      3, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO, OP_ADD, OP_JUMP]));
    lv[17] = LevelDef(L("斐波那契间", "Fibonacci Visitor"),
                      L("读入 n，输出斐波那契数列前 n 项（地砖已放好 0 和 1）。", "Read n and output the first n Fibonacci numbers (tiles hold 0 and 1)."),
                      [10], [0, 1, 1, 2, 3, 5, 8, 13, 21, 34],
                      4, prefill3(0, 1, PREFILL_NONE), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO,
                                                                  OP_ADD, OP_SUB, OP_BUMPUP, OP_BUMPDN,
                                                                  OP_JUMP, OP_JUMPZ, OP_JUMPN]));
    lv[18] = LevelDef(L("双手交换间", "Two-Handed Scrambler"),
                      L("没有地砖！用左手和右手把每两个数交换后输出。", "No tiles! Swap each pair using your left and right hands."),
                      [3, 8, -5, 2, 7, 7, 0, -4, 6, 1], [8, 3, 2, -5, 7, 7, -4, 0, 1, 6],
                      0, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_JUMP]));
    lv[19] = LevelDef(L("三张牌间", "Triple Scrambler"),
                      L("每三个数一组，倒序输出（c、b、a）；左手留住第一个数。", "For each triple output them reversed; park the first value in your left hand."),
                      [1, 2, 3, -4, 0, 6, 5, 5, 5, 9, -2, -2], [3, 2, 1, 6, 0, -4, 5, 5, 5, -2, -2, 9],
                      1, no_prefill(), allow_ops([OP_INBOX, OP_OUTBOX, OP_COPYFROM, OP_COPYTO,
                                                  OP_ADD, OP_SUB, OP_JUMP, OP_JUMPZ, OP_JUMPN]));
    return lv;
}

def build_refs() : Array[Array[Instr]] {
    val refs = new Array[Array[Instr]](LEVEL_COUNT, new Array[Instr](1, I(0, 0)));
    refs[0] = [I(OP_INBOX, 0), I(OP_OUTBOX, 0), I(OP_INBOX, 0), I(OP_OUTBOX, 0),
               I(OP_INBOX, 0), I(OP_OUTBOX, 0), I(OP_INBOX, 0), I(OP_OUTBOX, 0),
               I(OP_INBOX, 0), I(OP_OUTBOX, 0), I(OP_INBOX, 0), I(OP_OUTBOX, 0),
               I(OP_INBOX, 0), I(OP_OUTBOX, 0)];
    refs[1] = [I(OP_INBOX, 0), I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[2] = [I(OP_COPYFROM, 0), I(OP_OUTBOX, 0), I(OP_COPYFROM, 1), I(OP_OUTBOX, 0),
               I(OP_COPYFROM, 2), I(OP_OUTBOX, 0)];
    refs[3] = [I(OP_INBOX, 0), I(OP_COPYTO, 0), I(OP_INBOX, 0), I(OP_COPYTO, 1),
               I(OP_COPYFROM, 1), I(OP_OUTBOX, 0), I(OP_COPYFROM, 0), I(OP_OUTBOX, 0),
               I(OP_JUMP, 0)];
    refs[4] = [I(OP_INBOX, 0), I(OP_COPYTO, 0), I(OP_INBOX, 0), I(OP_ADD, 0),
               I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[5] = [I(OP_INBOX, 0), I(OP_JUMPZ, 0), I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[6] = [I(OP_INBOX, 0), I(OP_COPYTO, 0), I(OP_ADD, 0), I(OP_ADD, 0),
               I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[7] = [I(OP_INBOX, 0), I(OP_COPYTO, 0), I(OP_INBOX, 0), I(OP_COPYTO, 1),
               I(OP_COPYFROM, 0), I(OP_SUB, 1), I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[8] = [I(OP_INBOX, 0), I(OP_COPYTO, 0), I(OP_INBOX, 0), I(OP_COPYTO, 1),
               I(OP_SUB, 0), I(OP_JUMPN, 8), I(OP_COPYFROM, 1), I(OP_JUMP, 9),
               I(OP_COPYFROM, 0), I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[9] = [I(OP_INBOX, 0), I(OP_JUMPN, 3), I(OP_JUMP, 6), I(OP_COPYTO, 0),
               I(OP_COPYFROM, 1), I(OP_SUB, 0), I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[10] = [I(OP_INBOX, 0), I(OP_JUMPN, 4), I(OP_JUMPZ, 4), I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[11] = [I(OP_INBOX, 0), I(OP_COPYTO, 0), I(OP_ADD, 0), I(OP_COPYTO, 0),
                I(OP_ADD, 0), I(OP_COPYTO, 0), I(OP_ADD, 0), I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[12] = [I(OP_INBOX, 0), I(OP_COPYTO, 0), I(OP_INBOX, 0), I(OP_SUB, 0),
                I(OP_JUMPZ, 6), I(OP_JUMP, 0), I(OP_COPYFROM, 0), I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[13] = [I(OP_INBOX, 0), I(OP_COPYTO, 0), I(OP_COPYFROM, 0), I(OP_JUMPZ, 0),
                I(OP_OUTBOX, 0), I(OP_BUMPDN, 0), I(OP_JUMP, 2)];
    refs[14] = [I(OP_INBOX, 0), I(OP_COPYTO, 0), I(OP_INBOX, 0), I(OP_COPYTO, 1),
                I(OP_COPYFROM, 1), I(OP_JUMPZ, 11), I(OP_BUMPDN, 1), I(OP_COPYFROM, 2),
                I(OP_ADD, 0), I(OP_COPYTO, 2), I(OP_JUMP, 4), I(OP_COPYFROM, 2),
                I(OP_OUTBOX, 0), I(OP_COPYFROM, 1), I(OP_COPYTO, 2), I(OP_JUMP, 0)];
    refs[15] = [I(OP_INBOX, 0), I(OP_ADD, 0), I(OP_COPYTO, 0), I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[16] = [I(OP_INBOX, 0), I(OP_COPYTO, 0), I(OP_ADD, 0), I(OP_COPYTO, 1),
                I(OP_ADD, 1), I(OP_ADD, 0), I(OP_COPYTO, 1), I(OP_ADD, 1), I(OP_COPYTO, 1),
                I(OP_ADD, 1), I(OP_COPYTO, 1), I(OP_ADD, 1), I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[17] = [I(OP_INBOX, 0), I(OP_COPYTO, 2), I(OP_COPYFROM, 0), I(OP_OUTBOX, 0),
                I(OP_COPYFROM, 0), I(OP_ADD, 1), I(OP_COPYTO, 3), I(OP_COPYFROM, 1),
                I(OP_COPYTO, 0), I(OP_COPYFROM, 3), I(OP_COPYTO, 1), I(OP_BUMPDN, 2),
                I(OP_JUMPZ, 0), I(OP_JUMP, 2)];
    refs[18] = [I(OP_INBOX, 0), I(OP_INBOX, 1), I(OP_OUTBOX, 1), I(OP_OUTBOX, 0), I(OP_JUMP, 0)];
    refs[19] = [I(OP_INBOX, 0), I(OP_INBOX, 1), I(OP_COPYTO, 16), I(OP_INBOX, 1),
                I(OP_OUTBOX, 1), I(OP_COPYFROM, 16), I(OP_OUTBOX, 1), I(OP_OUTBOX, 0),
                I(OP_JUMP, 0)];
    return refs;
}

# ---------------------------------------------------------------- game state

var levels : Array[LevelDef] = new Array[LevelDef](1, empty_level());
var refs : Array[Array[Instr]] = new Array[Array[Instr]](1, new Array[Instr](1, I(0, 0)));
var size_par : Array[Int] = new Array[Int](LEVEL_COUNT, 0);
var step_par : Array[Int] = new Array[Int](LEVEL_COUNT, 0);
var cur_level : Int = 0;

# program editing
var program : Array[Instr] = new Array[Instr](MAX_PROG, I(0, 0));
var prog_len : Int = 0;
var cursor : Int = 0;
var pscroll : Int = 0;
var label_of : Array[Int] = new Array[Int](MAX_PROG, 0);

# per-level saved programs (rows are allocated lazily)
var saved_ops : Array[Array[Int]] = new Array[Array[Int]](LEVEL_COUNT, new Array[Int](1, 0));
var saved_args : Array[Array[Int]] = new Array[Array[Int]](LEVEL_COUNT, new Array[Int](1, 0));
var saved_lens : Array[Int] = new Array[Int](LEVEL_COUNT, -1);

# runtime
var inbox_vals : Array[Int] = new Array[Int](MAX_IO, 0);
var inbox_total : Int = 0;
var inbox_head : Int = 0;
var out_vals : Array[Int] = new Array[Int](MAX_IO, 0);
var out_len : Int = 0;
var tile_val : Array[Int] = new Array[Int](MAX_TILES, 0);
var tile_used : Array[Bool] = new Array[Bool](MAX_TILES, false);
var hand_used : Array[Bool] = new Array[Bool](2, false);
var hand_val : Array[Int] = new Array[Int](2, 0);
var pc : Int = 0;
var steps : Int = 0;
var started : Bool = false;

# CALL tools ("tool belt") and the call stack
var tool_instr : Array[Array[Instr]] = new Array[Array[Instr]](TOOLS_MAX, new Array[Instr](1, I(0, 0)));
var tool_len : Array[Int] = new Array[Int](TOOLS_MAX, 0);
var tool_count : Int = 0;
var call_stack : Array[Int] = new Array[Int](CALL_STACK_MAX, 0);
var call_sp : Int = 0;

# conveyor belt slide animation
var inbox_slide : Int = 0;
var out_slide : Int = 0;

# transient toast message shown at the bottom of the panel
var toast_msg : String = "";
var toast_until : Int = 0;

var mode : Int = MODE_EDIT;
var result_ok : Bool = false;
var result_msg : String = "";
var show_help : Bool = false;
var speed_idx : Int = 1;

# worker animation
var wx : Int = WORKER_X;
var wy : Int = WORKER_Y;
var wtx : Int = WORKER_X;
var wty : Int = WORKER_Y;
var pending : Bool = false;
var pend_op : Int = 0;
var pend_arg : Int = 0;

# palette for the current level
var palette_ops : Array[Int] = new Array[Int](OP_COUNT, 0);
var palette_count : Int = 0;

# rendering resources
var screen : Surface;
var bg : Surface;
var f14 : Font;
var f18 : Font;
var f28 : Font;

# ---------------------------------------------------------------- helpers

def op_has_tile(op : Int) : Bool {
    return OP_COPYFROM <= op and op <= OP_BUMPDN;
}

def op_is_jump(op : Int) : Bool {
    return OP_JUMP <= op and op <= OP_JUMPN;
}

# levels from DUAL_FROM on give the worker a left and a right hand; earlier
# levels keep the classic single-hand semantics (hand bits are ignored)
def dual_mode() : Bool {
    return cur_level >= DUAL_FROM;
}

# operand encoding:
#   INBOX/OUTBOX  arg = hand (0/1)
#   tile ops      arg = tile (0..14) | hand << 4
#   JUMPZ/JUMPN   arg = target (0..99) | hand << 7   (JUMP: plain target)
#   CALL          arg = tool index (0..2)
def arg_tile(arg : Int) : Int {
    return arg & 15;
}

def arg_target(arg : Int) : Int {
    return arg & 127;
}

def hand_name(h : Int) : String {
    return "L" if h == 0 else "R";
}

def decode_hand(op : Int, arg : Int) : Int {
    if (not dual_mode()) {
        return 0;
    }
    if (op == OP_INBOX or op == OP_OUTBOX) {
        return arg & 1;
    }
    if (op_has_tile(op)) {
        return (arg >> 4) & 1;
    }
    return (arg >> 7) & 1;
}

def jump_to(target : Int) : Unit {
    if (pc >= TOOL_BASE) {
        pc = TOOL_BASE + ((pc - TOOL_BASE) / TOOL_PROG_MAX) * TOOL_PROG_MAX + target;
    } else {
        pc = target;
    }
}

# the instruction the program counter currently points at (main or tool space);
# op < 0 marks "past the end" (implicit tool return / program finish)
def cur_instr() : Instr {
    if (pc >= TOOL_BASE) {
        val t = (pc - TOOL_BASE) / TOOL_PROG_MAX;
        val idx = (pc - TOOL_BASE) % TOOL_PROG_MAX;
        if (idx < tool_len[t]) {
            return tool_instr[t][idx];
        }
        return I(-1, 0);
    }
    if (pc < prog_len) {
        return program[pc];
    }
    return I(-1, 0);
}

def cur() : LevelDef {
    return levels[cur_level];
}

def refresh_labels() : Unit {
    var next_letter = 1;
    for (li in 0:prog_len) {
        var targeted = false;
        for (j in 0:prog_len) {
            if (op_is_jump(program[j].op) and arg_target(program[j].arg) == li) {
                targeted = true;
            }
        }
        label_of[li] = 0;
        if (targeted and next_letter <= 26) {
            label_of[li] = next_letter;
            next_letter += 1;
        }
    }
}

def build_palette() : Unit {
    palette_count = 0;
    for (op in 0:OP_COUNT) {
        if (cur().allowed[op]) {
            palette_ops[palette_count] = op;
            palette_count += 1;
        }
    }
}

def reset_runtime() : Unit {
    val lv = cur();
    for (i in 0:lv.inbox.length()) {
        inbox_vals[i] = lv.inbox[i];
    }
    inbox_total = lv.inbox.length();
    inbox_head = 0;
    out_len = 0;
    for (i in 0:MAX_TILES) {
        tile_used[i] = false;
        tile_val[i] = 0;
    }
    for (i in 0:lv.tiles) {
        if (lv.prefill[i] != PREFILL_NONE) {
            tile_val[i] = lv.prefill[i];
            tile_used[i] = true;
        }
    }
    hand_used[0] = false;
    hand_used[1] = false;
    hand_val[0] = 0;
    hand_val[1] = 0;
    pc = 0;
    steps = 0;
    call_sp = 0;
    inbox_slide = 0;
    out_slide = 0;
    pending = false;
    wx = WORKER_X;
    wy = WORKER_Y;
    wtx = WORKER_X;
    wty = WORKER_Y;
}

# ---------------------------------------------------------------- engine

def err(msg : String) : Unit {
    mode = MODE_DONE;
    result_ok = false;
    result_msg = msg;
}

def tile_empty_msg(t : Int) : String {
    return L("地砖 " + "%d" % (t,) + " 上什么都没有。", "Tile " + "%d" % (t,) + " is empty.");
}

def hands_needed_msg(name : String) : String {
    return L(name + " 需要先拿一个数在手里。", name + " needs a value in your hands.");
}

def mismatch_msg(index : Int, want : Int, got : Int) : String {
    return L("第 " + "%d" % (index,) + " 个输出应该是 " + "%d" % (want,) + "，却是 " + "%d" % (got,) + "。",
             "Output #" + "%d" % (index,) + " should be " + "%d" % (want,) + " but got " + "%d" % (got,) + ".");
}

def finish_run() : Unit {
    mode = MODE_DONE;
    if (out_len == cur().expected.length()) {
        result_ok = true;
        result_msg = L("干得好！老板很满意。", "PASSED! The boss is happy.");
    } else {
        result_ok = false;
        result_msg = L("程序结束了，但发件槽还不对：应有 " + "%d" % (cur().expected.length(),)
                       + " 个，实际 " + "%d" % (out_len,) + " 个。",
                       "Program ended but the outbox is wrong: expected "
                       + "%d" % (cur().expected.length(),) + ", got " + "%d" % (out_len,) + ".");
    }
}

# Execute exactly one instruction. Returns false when the program stopped.
def step_engine() : Bool {
    var op = 0;
    var arg = 0;
    if (pc >= TOOL_BASE) {
        val t = (pc - TOOL_BASE) / TOOL_PROG_MAX;
        val idx = (pc - TOOL_BASE) % TOOL_PROG_MAX;
        if (idx >= tool_len[t]) {
            # running past a tool body is the implicit return
            if (call_sp <= 0) {
                err(L("工具结束了，但没有地方可以返回。", "The tool ended with nowhere to return to."));
                return false;
            }
            call_sp = call_sp - 1;
            pc = call_stack[call_sp];
            steps += 1;
            return true;
        }
        op = tool_instr[t][idx].op;
        arg = tool_instr[t][idx].arg;
    } else {
        if (pc >= prog_len) {
            finish_run();
            return false;
        }
        op = program[pc].op;
        arg = program[pc].arg;
    }
    val hand = decode_hand(op, arg);
    if (op == OP_CALL) {
        if (arg < 0 or arg >= TOOLS_MAX or tool_len[arg] == 0) {
            err(L("装备栏还没有这个工具，先保存一个。", "That tool slot is empty; save one first."));
            return false;
        }
        if (call_sp >= CALL_STACK_MAX) {
            err(L("工具嵌套太深了！", "Tools are nested too deeply!"));
            return false;
        }
        call_stack[call_sp] = pc + 1;
        call_sp += 1;
        pc = TOOL_BASE + arg * TOOL_PROG_MAX;
        steps += 1;
        return true;
    }
    if (op == OP_INBOX) {
        if (inbox_head >= inbox_total) {
            finish_run();
            return false;
        }
        hand_val[hand] = inbox_vals[inbox_head];
        hand_used[hand] = true;
        inbox_head += 1;
        inbox_slide = CARD_STEP;
        pc += 1;
        steps += 1;
        return true;
    }
    if (op == OP_OUTBOX) {
        if (not hand_used[hand]) {
            err(hands_needed_msg(OP_NAMES[op] + " " + hand_name(hand)));
            return false;
        }
        out_vals[out_len] = hand_val[hand];
        out_len += 1;
        hand_used[hand] = false;
        out_slide = CARD_STEP;
        pc += 1;
        if (out_len > cur().expected.length()) {
            err(mismatch_msg(out_len, 0, out_vals[out_len - 1]));
            return false;
        }
        if (out_vals[out_len - 1] != cur().expected[out_len - 1]) {
            err(mismatch_msg(out_len, cur().expected[out_len - 1], out_vals[out_len - 1]));
            return false;
        }
        steps += 1;
        return true;
    }
    if (op_has_tile(op)) {
        val tile = arg_tile(arg);
        if (op == OP_COPYTO) {
            if (not hand_used[hand]) {
                err(hands_needed_msg(OP_NAMES[op] + " " + hand_name(hand)));
                return false;
            }
            tile_val[tile] = hand_val[hand];
            tile_used[tile] = true;
        } else {
            if (not tile_used[tile]) {
                err(tile_empty_msg(tile));
                return false;
            }
            if (op == OP_COPYFROM) {
                hand_val[hand] = tile_val[tile];
                hand_used[hand] = true;
            }
            if (op == OP_ADD or op == OP_SUB) {
                if (not hand_used[hand]) {
                    err(hands_needed_msg(OP_NAMES[op] + " " + hand_name(hand)));
                    return false;
                }
                if (op == OP_ADD) {
                    hand_val[hand] = hand_val[hand] + tile_val[tile];
                } else {
                    hand_val[hand] = hand_val[hand] - tile_val[tile];
                }
            }
            if (op == OP_BUMPUP or op == OP_BUMPDN) {
                if (op == OP_BUMPUP) {
                    tile_val[tile] += 1;
                } else {
                    tile_val[tile] = tile_val[tile] - 1;
                }
                hand_val[hand] = tile_val[tile];
                hand_used[hand] = true;
            }
        }
        pc += 1;
    } else {
        if (op == OP_JUMPZ or op == OP_JUMPN) {
            if (not hand_used[hand]) {
                err(hands_needed_msg(OP_NAMES[op] + " " + hand_name(hand)));
                return false;
            }
        }
        if (op == OP_JUMP) {
            jump_to(arg);
        } else {
            if (op == OP_JUMPZ) {
                if (hand_val[hand] == 0) {
                    jump_to(arg_target(arg));
                } else {
                    pc += 1;
                }
            } else {
                if (op == OP_JUMPN) {
                    if (hand_val[hand] < 0) {
                        jump_to(arg_target(arg));
                    } else {
                        pc += 1;
                    }
                } else {
                    pc += 1;
                }
            }
        }
    }
    steps += 1;
    if (steps > STEP_LIMIT) {
        err(L("步数太多，老板看不下去了！", "Too many steps! The boss gave up."));
        return false;
    }
    return true;
}

# ---------------------------------------------------------------- editing

def clamp_view() : Unit {
    if (cursor < 0) {
        cursor = 0;
    }
    if (prog_len > 0 and cursor >= prog_len) {
        cursor = prog_len - 1;
    }
    if (cursor < pscroll) {
        pscroll = cursor;
    }
    if (cursor >= pscroll + PROG_ROWS) {
        pscroll = cursor - PROG_ROWS + 1;
    }
    if (pscroll < 0) {
        pscroll = 0;
    }
}

def insert_instr(op : Int) : Unit {
    if (mode != MODE_EDIT) {
        return unit;
    }
    if (prog_len >= MAX_PROG) {
        return unit;
    }
    var at = cursor + 1;
    if (prog_len == 0) {
        at = 0;
    }
    var i = prog_len;
    while (i > at) {
        program[i] = program[i - 1];
        i = i - 1;
    }
    program[at] = I(op, 0);
    prog_len += 1;
    cursor = at;
    for (j in 0:prog_len) {
        if (op_is_jump(program[j].op) and arg_target(program[j].arg) >= at) {
            program[j] = I(program[j].op, program[j].arg + 1);
        }
    }
    refresh_labels();
    clamp_view();
}

def delete_instr() : Unit {
    if (mode != MODE_EDIT or prog_len == 0) {
        return unit;
    }
    val at = cursor;
    var i = at;
    while (i < prog_len - 1) {
        program[i] = program[i + 1];
        i += 1;
    }
    prog_len = prog_len - 1;
    for (j in 0:prog_len) {
        if (op_is_jump(program[j].op)) {
            val hand_bits = program[j].arg & 128;
            var t = arg_target(program[j].arg);
            if (t > at) {
                t = t - 1;
            }
            if (t >= prog_len) {
                t = prog_len - 1;
            }
            if (t < 0) {
                t = 0;
            }
            program[j] = I(program[j].op, t | hand_bits);
        }
    }
    if (cursor >= prog_len) {
        cursor = prog_len - 1;
    }
    if (cursor < 0) {
        cursor = 0;
    }
    refresh_labels();
    clamp_view();
}

def bump_operand(delta : Int, hand_mode : Bool) : Unit {
    if (mode != MODE_EDIT or prog_len == 0 or cursor >= prog_len) {
        return unit;
    }
    val op = program[cursor].op;
    val arg = program[cursor].arg;
    if (op == OP_CALL) {
        if (tool_count > 0) {
            var next = arg + delta;
            if (next < 0) {
                next = tool_count - 1;
            }
            if (next >= tool_count) {
                next = 0;
            }
            program[cursor] = I(op, next);
        }
        return unit;
    }
    if (op == OP_INBOX or op == OP_OUTBOX) {
        if (dual_mode()) {
            program[cursor] = I(op, (arg + 1) & 1);
        }
        return unit;
    }
    if (op_has_tile(op)) {
        if (hand_mode and dual_mode()) {
            program[cursor] = I(op, arg ^ 16);
            return unit;
        }
        val tiles = cur().tiles;
        var next = ((arg & 15) + delta) % tiles;
        if (next < 0) {
            next += tiles;
        }
        program[cursor] = I(op, (arg & -16) | next);
        return unit;
    }
    if (op_is_jump(op)) {
        if (hand_mode and dual_mode() and op != OP_JUMP) {
            program[cursor] = I(op, arg ^ 128);
            return unit;
        }
        var next = (arg_target(arg) + delta) % prog_len;
        if (next < 0) {
            next += prog_len;
        }
        program[cursor] = I(op, next);
        refresh_labels();
    }
}

def clear_program() : Unit {
    if (mode != MODE_EDIT) {
        return unit;
    }
    prog_len = 0;
    cursor = 0;
    pscroll = 0;
    refresh_labels();
}

def set_toast(msg : String) : Unit {
    toast_msg = msg;
    toast_until = time.get_ticks() + 2800;
}

var tool_rows_ready : Bool = false;

def ensure_tool_rows() : Unit {
    if (not tool_rows_ready) {
        for (i in 0:TOOLS_MAX) {
            tool_instr[i] = new Array[Instr](TOOL_PROG_MAX, I(0, 0));
        }
        tool_rows_ready = true;
    }
}

def save_tool() : Unit {
    if (mode != MODE_EDIT) {
        return unit;
    }
    if (prog_len == 0) {
        set_toast(L("程序是空的，没什么可存。", "Nothing to save - the program is empty."));
        return unit;
    }
    if (prog_len > TOOL_PROG_MAX) {
        set_toast(L("工具最多 " + "%d" % (TOOL_PROG_MAX,) + " 行。", "Tools are limited to " + "%d" % (TOOL_PROG_MAX,) + " lines."));
        return unit;
    }
    for (i in 0:prog_len) {
        if (program[i].op == OP_CALL) {
            set_toast(L("工具里不能再包含 CALL。", "Tools cannot contain CALL."));
            return unit;
        }
    }
    if (tool_count >= TOOLS_MAX) {
        set_toast(L("装备栏满了（最多 " + "%d" % (TOOLS_MAX,) + " 个）。", "The tool belt is full (max " + "%d" % (TOOLS_MAX,) + ")."));
        return unit;
    }
    ensure_tool_rows();
    for (i in 0:prog_len) {
        tool_instr[tool_count][i] = I(program[i].op, program[i].arg);
    }
    tool_len[tool_count] = prog_len;
    tool_count += 1;
    set_toast(L("已保存为 T" + "%d" % (tool_count,) + "，共 " + "%d" % (prog_len,) + " 行。",
                "Saved as T" + "%d" % (tool_count,) + " (" + "%d" % (prog_len,) + " lines)."));
}

def delete_tool(slot : Int) : Unit {
    if (slot < 0 or slot >= tool_count) {
        return unit;
    }
    var i = slot;
    while (i < TOOLS_MAX - 1) {
        tool_instr[i] = tool_instr[i + 1];
        tool_len[i] = tool_len[i + 1];
        i += 1;
    }
    tool_len[TOOLS_MAX - 1] = 0;
    tool_count = tool_count - 1;
    for (j in 0:prog_len) {
        if (program[j].op == OP_CALL) {
            var a = program[j].arg;
            if (a == slot) {
                a = 0;
            } else {
                if (a > slot) {
                    a = a - 1;
                }
            }
            program[j] = I(OP_CALL, a);
        }
    }
    set_toast(L("已删除工具。", "Tool removed."));
}

def tool_slot_rect(i : Int) : Btn {
    return Btn(718 + i * 62, TOOL_Y, 58, 30, 200 + i, "");
}

# ---------------------------------------------------------------- level mgmt

def ensure_saved(slot : Int) : Unit {
    if (saved_lens[slot] < 0) {
        saved_ops[slot] = new Array[Int](MAX_PROG, 0);
        saved_args[slot] = new Array[Int](MAX_PROG, 0);
        saved_lens[slot] = 0;
    }
}

def save_current_program() : Unit {
    if (cur_level < 0 or cur_level >= LEVEL_COUNT) {
        return unit;
    }
    ensure_saved(cur_level);
    for (i in 0:prog_len) {
        saved_ops[cur_level][i] = program[i].op;
        saved_args[cur_level][i] = program[i].arg;
    }
    saved_lens[cur_level] = prog_len;
}

def restore_program() : Unit {
    ensure_saved(cur_level);
    prog_len = saved_lens[cur_level];
    if (prog_len > MAX_PROG) {
        prog_len = MAX_PROG;
    }
    for (i in 0:prog_len) {
        program[i] = I(saved_ops[cur_level][i], saved_args[cur_level][i]);
    }
    cursor = prog_len - 1;
    if (cursor < 0) {
        cursor = 0;
    }
    pscroll = 0;
    refresh_labels();
    clamp_view();
}

def load_level(index : Int) : Unit {
    save_current_program();
    cur_level = index;
    if (cur_level < 0) {
        cur_level = 0;
    }
    if (cur_level >= LEVEL_COUNT) {
        cur_level = LEVEL_COUNT - 1;
    }
    restore_program();
    build_palette();
    reset_runtime();
    mode = MODE_EDIT;
    started = false;
    result_msg = "";
}

def load_ref_program() : Unit {
    val ref = refs[cur_level];
    prog_len = ref.length();
    for (i in 0:prog_len) {
        program[i] = I(ref[i].op, ref[i].arg);
    }
    cursor = 0;
    pscroll = 0;
    refresh_labels();
}

# Compute size/step par by simulating each reference solution once at boot.
# This doubles as a self-check of the built-in solutions.
def compute_pars() : Unit {
    for (i in 0:LEVEL_COUNT) {
        cur_level = i;
        load_ref_program();
        reset_runtime();
        mode = MODE_RUN;
        var guard = 0;
        while (mode == MODE_RUN and guard < STEP_LIMIT * 2) {
            step_engine();
            guard += 1;
        }
        size_par[i] = prog_len;
        step_par[i] = steps;
        if (not result_ok) {
            print("hrm: reference solution for level " + "%d" % (i + 1,) + " FAILED: " + result_msg);
        }
    }
    cur_level = 0;
    prog_len = 0;
    cursor = 0;
    pscroll = 0;
    refresh_labels();
}

# ---------------------------------------------------------------- run control

def do_run() : Unit {
    reset_runtime();
    started = true;
    mode = MODE_RUN;
    pending = false;
}

def do_stop() : Unit {
    mode = MODE_EDIT;
    started = false;
    reset_runtime();
}

def do_step() : Unit {
    if (mode == MODE_DONE or mode == MODE_RUN) {
        return unit;
    }
    if (not started) {
        reset_runtime();
        started = true;
    }
    mode = MODE_STEP;
    step_engine();
}

def dismiss_done() : Unit {
    mode = MODE_EDIT;
    started = false;
    reset_runtime();
}

def station_x(op : Int, arg : Int) : Int {
    if (op == OP_INBOX) {
        return STATION_IN_X;
    }
    if (op == OP_OUTBOX) {
        return STATION_OUT_X;
    }
    if (op_has_tile(op)) {
        return TILE_X0 + (arg_tile(arg) % 5) * TILE_STEP_X + TILE_W / 2;
    }
    return wx;
}

def station_y(op : Int, arg : Int) : Int {
    if (op == OP_INBOX or op == OP_OUTBOX) {
        return STATION_Y;
    }
    if (op_has_tile(op)) {
        return TILE_Y0 + (arg_tile(arg) / 5) * TILE_STEP_Y + TILE_H / 2;
    }
    return wy;
}

def move_worker(speed : Int) : Bool {
    val dx = wtx - wx;
    val dy = wty - wy;
    if (dx == 0 and dy == 0) {
        return true;
    }
    if (dx * dx + dy * dy <= speed * speed) {
        wx = wtx;
        wy = wty;
        return true;
    }
    var ax = dx;
    if (ax < 0) {
        ax = 0 - ax;
    }
    var ay = dy;
    if (ay < 0) {
        ay = 0 - ay;
    }
    val len = ax + ay;
    wx += dx * speed / len;
    wy += dy * speed / len;
    return false;
}

def update_run() : Unit {
    if (mode != MODE_RUN) {
        return unit;
    }
    # jumps resolve instantly; station instructions wait for the worker to walk;
    # the loop must also stop as soon as the engine finishes (win/fail/error),
    # otherwise ending on an empty INBOX spins forever inside one frame
    var busy = true;
    while (busy and mode == MODE_RUN) {
        busy = false;
        if (pending) {
            if (move_worker(SPEEDS[speed_idx])) {
                pending = false;
                step_engine();
                busy = true;
            }
        } else {
            val ins = cur_instr();
            if (ins.op < 0 or op_is_jump(ins.op) or ins.op == OP_CALL) {
                step_engine();
                busy = true;
            } else {
                pend_op = ins.op;
                pend_arg = ins.arg;
                wtx = station_x(ins.op, pend_arg);
                wty = station_y(ins.op, pend_arg);
                if (speed_idx >= 4 or (wx == wtx and wy == wty)) {
                    step_engine();
                    busy = true;
                } else {
                    pending = true;
                }
            }
        }
    }
    # keep the program view centered on the program counter
    if (pc < pscroll) {
        pscroll = pc;
    }
    if (pc >= pscroll + PROG_ROWS) {
        pscroll = pc - PROG_ROWS + 1;
    }
    if (pscroll < 0) {
        pscroll = 0;
    }
}

# ---------------------------------------------------------------- boot init

val frame_limit = parse_int("GAME_FRAMES", 0);
val screenshot = process.environment("GAME_SCREENSHOT");
val autoplay = process.environment("GAME_AUTOPLAY") == "1";
# GAME_DEMO=1 runs the reference solution of the start level with the normal
# walk animation (for screenshots); GAME_AUTOPLAY stays instant for CI.
val demo = process.environment("GAME_DEMO") == "1";
val start_level = parse_int("GAME_LEVEL", 1) - 1;

detect_font();
levels = build_levels();
refs = build_refs();
compute_pars();

display.init();
screen = display.set_mode(WIDTH, HEIGHT);
bg = image.create(WIDTH, HEIGHT);
display.set_caption("mugame hrm - human resource machine");
if (font_path == "") {
    f14 = font.default_font(14);
    f18 = font.default_font(18);
    f28 = font.default_font(28);
} else {
    f14 = font.load(font_path, 14);
    f18 = font.load(font_path, 18);
    f28 = font.load(font_path, 28);
}

if (0 <= start_level and start_level < LEVEL_COUNT) {
    cur_level = start_level;
}
load_level(cur_level);
if (autoplay or demo) {
    load_ref_program();
    do_run();
    if (autoplay) {
        speed_idx = 4;
    }
}

# GAME_SELFTEST=1 exercises the editor APIs headlessly and exits.
if (process.environment("GAME_SELFTEST") == "1") {
    var st_failures : Int = 0;

    def st_check(name : String, ok : Bool) : Unit {
        if (ok) {
            print("hrm: selftest " + name + " ok");
        } else {
            st_failures += 1;
            print("hrm: selftest " + name + " FAILED");
        }
        return unit;
    }

    cur_level = 3;
    load_level(cur_level);
    clear_program();
    insert_instr(OP_INBOX);
    insert_instr(OP_COPYTO);
    insert_instr(OP_INBOX);
    insert_instr(OP_COPYTO);
    insert_instr(OP_COPYFROM);
    insert_instr(OP_OUTBOX);
    insert_instr(OP_COPYFROM);
    insert_instr(OP_OUTBOX);
    insert_instr(OP_JUMP);
    program[8] = I(OP_JUMP, 0);
    program[3] = I(OP_COPYTO, 1);
    program[4] = I(OP_COPYFROM, 1);
    program[6] = I(OP_COPYFROM, 0);
    refresh_labels();
    do_run();
    while (mode == MODE_RUN) {
        step_engine();
    }
    st_check("scripted scramble program passes level 4", result_ok);
    st_check("jump line got label a", label_of[0] == 1);
    mode = MODE_EDIT;

    # operand cycling wraps around the tile count (3 tiles: 0..2)
    cursor = 1;
    bump_operand(1, false);
    bump_operand(1, false);
    st_check("COPYTO operand advanced to 2", program[1].arg == 2);
    bump_operand(1, false);
    st_check("COPYTO operand wraps to 0", program[1].arg == 0);

    # inserting above a jump target shifts the target; deleting shifts back
    program[8] = I(OP_JUMP, 4);
    refresh_labels();
    cursor = 2;
    insert_instr(OP_INBOX);
    st_check("jump target shifted on insert", program[9].arg == 5);
    cursor = 3;
    delete_instr();
    st_check("jump target restored on delete", program[8].arg == 4);

    # editing is refused while the program runs
    val before = prog_len;
    mode = MODE_RUN;
    insert_instr(OP_INBOX);
    delete_instr();
    st_check("edit blocked during run", prog_len == before);

    # regression: update_run used to spin forever inside one frame when the
    # program ended on an empty INBOX or a boss error while the worker was
    # already standing on the station - the result overlay never rendered.
    mode = MODE_EDIT;
    cur_level = 1;
    load_level(cur_level);
    load_ref_program();
    reset_runtime();
    started = true;
    mode = MODE_RUN;
    inbox_head = inbox_total;
    wx = STATION_IN_X;
    wy = STATION_Y;
    wtx = wx;
    wty = wy;
    pending = false;
    update_run();
    st_check("run frame ends when INBOX finds an empty inbox", mode == MODE_DONE);

    mode = MODE_EDIT;
    cur_level = 0;
    load_level(cur_level);
    clear_program();
    insert_instr(OP_OUTBOX);
    reset_runtime();
    started = true;
    mode = MODE_RUN;
    wx = STATION_OUT_X;
    wy = STATION_Y;
    wtx = wx;
    wty = wy;
    pending = false;
    update_run();
    st_check("run frame ends on a boss error", mode == MODE_DONE and not result_ok);

    # full animated run of the level-2 loop at instant speed must finish and win
    mode = MODE_EDIT;
    cur_level = 1;
    load_level(cur_level);
    load_ref_program();
    speed_idx = 4;
    do_run();
    var frames_used : Int = 0;
    while (mode == MODE_RUN and frames_used < 100) {
        update_run();
        frames_used += 1;
    }
    st_check("animated level-2 loop run finishes and passes", mode == MODE_DONE and result_ok);
    st_check("animated run needed only a couple of frames", frames_used <= 2);

    # dual hands: the level-19 reference swaps pairs without any tiles
    mode = MODE_EDIT;
    cur_level = 18;
    load_level(cur_level);
    load_ref_program();
    do_run();
    while (mode == MODE_RUN) {
        step_engine();
    }
    st_check("dual-hand tileless swap passes level 19", result_ok);

    # tool belt: save a straight-line single-pair multiplier, then drive it
    # with CALL from a small loop on the multiplication level
    mode = MODE_EDIT;
    cur_level = 14;
    load_level(cur_level);
    clear_program();
    insert_instr(OP_INBOX);
    insert_instr(OP_COPYTO);
    insert_instr(OP_INBOX);
    insert_instr(OP_COPYTO);
    program[3] = I(OP_COPYTO, 1);
    insert_instr(OP_COPYFROM);
    program[4] = I(OP_COPYFROM, 1);
    insert_instr(OP_JUMPZ);
    program[5] = I(OP_JUMPZ, 11);
    insert_instr(OP_BUMPDN);
    program[6] = I(OP_BUMPDN, 1);
    insert_instr(OP_COPYFROM);
    program[7] = I(OP_COPYFROM, 2);
    insert_instr(OP_ADD);
    program[8] = I(OP_ADD, 0);
    insert_instr(OP_COPYTO);
    program[9] = I(OP_COPYTO, 2);
    insert_instr(OP_JUMP);
    program[10] = I(OP_JUMP, 4);
    save_tool();
    st_check("tool saved to the belt", tool_count == 1);
    clear_program();
    insert_instr(OP_CALL);
    insert_instr(OP_COPYFROM);
    program[1] = I(OP_COPYFROM, 2);
    insert_instr(OP_OUTBOX);
    insert_instr(OP_COPYFROM);
    program[3] = I(OP_COPYFROM, 1);
    insert_instr(OP_COPYTO);
    program[4] = I(OP_COPYTO, 2);
    insert_instr(OP_JUMP);
    program[5] = I(OP_JUMP, 0);
    do_run();
    while (mode == MODE_RUN) {
        step_engine();
    }
    st_check("CALL tool multiplies every pair", result_ok);

    # hand operand toggling needs a dual-hand level; tools can be removed
    mode = MODE_EDIT;
    cur_level = 18;
    load_level(cur_level);
    clear_program();
    insert_instr(OP_COPYFROM);
    cursor = 0;
    program[0] = I(OP_COPYFROM, 2);
    bump_operand(1, true);
    st_check("hand bit toggles on tile ops", program[0].arg == 18);
    bump_operand(1, true);
    st_check("hand bit toggles back", program[0].arg == 2);
    delete_tool(0);
    st_check("tool deleted from the belt", tool_count == 0);

    if (st_failures == 0) {
        print("hrm: selftest OK");
    } else {
        print("hrm: selftest FAILED - " + "%d" % (st_failures,) + " check(s)");
    }
    font.destroy(f14);
    font.destroy(f18);
    font.destroy(f28);
    display.quit();
    if (st_failures > 0) {
        process.exit(1);
    }
    process.exit(0);
}



# ---------------------------------------------------------------- rendering

def ink() : Color {
    return rgb(30, 26, 22);
}

def build_background() : Unit {
    # top bar and right panel base
    bg.fill_rect(rgb(26, 32, 44), 0, 0, WIDTH, TOP_H);
    bg.fill_rect(rgb(30, 36, 48), PANEL_X, TOP_H, WIDTH - PANEL_X, HEIGHT - TOP_H);
    bg.fill_rect(rgb(16, 20, 28), PANEL_X, TOP_H, 2, HEIGHT - TOP_H);
    # office wall with subtle two-tone stripes
    bg.fill_rect(rgb(178, 170, 152), 0, TOP_H, PANEL_X, 150);
    var sx : Int = 0;
    while (sx < PANEL_X) {
        if ((sx / 30) % 2 == 0) {
            bg.fill_rect(rgb(171, 163, 145), sx, TOP_H, 30, 150);
        }
        sx += 30;
    }
    # baseboard
    bg.fill_rect(rgb(108, 96, 78), 0, TOP_H + 150, PANEL_X, 8);
    bg.fill_rect(rgb(84, 74, 60), 0, TOP_H + 156, PANEL_X, 2);
    # wooden floor with checker tint and speckle noise
    bg.fill_rect(rgb(203, 192, 168), 0, TOP_H + 158, PANEL_X, HEIGHT - TOP_H - 158);
    var cy : Int = TOP_H + 158;
    while (cy < HEIGHT) {
        var cx : Int = 0;
        while (cx < PANEL_X) {
            if (((cx / 26) + (cy / 26)) % 2 == 0) {
                bg.fill_rect(rgba(90, 70, 40, 12), cx, cy, 26, 26);
            }
            cx += 26;
        }
        cy += 26;
    }
    var rng : Int = 20261116;
    for (k in 0:420) {
        rng = (rng * 1103515245 + 12345) & 2147483647;
        val nx = rng % (PANEL_X - 4);
        rng = (rng * 1103515245 + 12345) & 2147483647;
        val ny = TOP_H + 166 + rng % (HEIGHT - TOP_H - 172);
        bg.fill_rect(rgba(60, 44, 24, 22), nx, ny, 2, 2);
    }
    # conveyor belt frames: pick-up belt (left) and drop-off belt (right)
    bg.fill_rect(rgb(96, 86, 72), 0, 234, 132, 4);
    bg.fill_rect(rgb(74, 66, 56), 0, 238, 132, 10);
    bg.fill_rect(rgb(96, 86, 72), 470, 234, 130, 4);
    bg.fill_rect(rgb(74, 66, 56), 470, 238, 130, 10);
    for (k in 0:5) {
        draw.circle(bg, rgb(126, 114, 98), 12 + k * 26, 243, 5, 0);
        draw.circle(bg, rgb(70, 62, 54), 12 + k * 26, 243, 2, 0);
        draw.circle(bg, rgb(126, 114, 98), 482 + k * 26, 243, 5, 0);
        draw.circle(bg, rgb(70, 62, 54), 482 + k * 26, 243, 2, 0);
    }
    # soft vignette on the floor edges
    bg.fill_rect(rgba(0, 0, 0, 26), 0, TOP_H, 5, HEIGHT - TOP_H);
    bg.fill_rect(rgba(0, 0, 0, 26), PANEL_X - 5, TOP_H, 5, HEIGHT - TOP_H);
    bg.fill_rect(rgba(0, 0, 0, 26), 0, HEIGHT - 5, PANEL_X, 5);
}

def draw_belts() : Unit {
    val dash_off = (time.get_ticks() / 40) % 26;
    for (k in 0:7) {
        val dx = k * 26 + dash_off;
        if (dx < 124) {
            draw.fill_rect(screen, rgb(150, 138, 116), dx, 241, 12, 3);
        }
        val ox = 476 + k * 26 + dash_off;
        if (ox < 594) {
            draw.fill_rect(screen, rgb(150, 138, 116), ox, 241, 12, 3);
        }
    }
}

def draw_card(x : Int, y : Int, value : Int, w : Int, h : Int, border : Color) : Unit {
    draw.fill_rect(screen, rgb(244, 238, 226), x, y, w, h);
    draw.rect(screen, border, x, y, w, h, 2);
    font.draw_centered(screen, f18, "%d" % (value,), ink(), x + w / 2, y + h / 2);
}

def draw_inbox() : Unit {
    draw.fill_rect(screen, rgb(64, 56, 48), INBOX_X - 8, 62, CARD_W + 16, 26);
    font.draw_centered(screen, f14, "INBOX", rgb(255, 244, 214), INBOX_X + CARD_W / 2, 75);
    var remaining = inbox_total - inbox_head;
    if (remaining < 0) {
        remaining = 0;
    }
    var shown = remaining;
    if (shown > 4) {
        shown = 4;
    }
    for (k in 0:shown) {
        val x = PICK_X - k * CARD_STEP - inbox_slide;
        if (x > 0 - CARD_W) {
            draw_card(x, BELT_CARD_Y, inbox_vals[inbox_head + k], CARD_W, CARD_H, ink());
        }
    }
    font.draw(screen, f14, "x" + "%d" % (remaining,), rgba(70, 60, 40, 210), 14, 252);
    if (pending and pend_op == OP_INBOX) {
        draw.rect(screen, YELLOW, PICK_X - inbox_slide - 4, BELT_CARD_Y - 4, CARD_W + 8, CARD_H + 8, 2);
    }
}

def draw_outbox() : Unit {
    draw.fill_rect(screen, rgb(64, 56, 48), OUTBOX_X - 8, 62, CARD_W + 16, 26);
    font.draw_centered(screen, f14, "OUTBOX", rgb(214, 240, 255), OUTBOX_X + CARD_W / 2, 75);
    var shown = out_len;
    if (shown > 2) {
        shown = 2;
    }
    for (j in 0:shown) {
        val x = DROP_X + j * CARD_STEP + (CARD_STEP - out_slide);
        if (x < 596) {
            draw_card(x, BELT_CARD_Y, out_vals[out_len - 1 - j], CARD_W, CARD_H, ink());
        }
    }
    font.draw(screen, f14, "%d" % (out_len,) + "/" + "%d" % (cur().expected.length(),),
             rgba(70, 60, 40, 210), 500, 252);
    if (pending and pend_op == OP_OUTBOX) {
        draw.rect(screen, YELLOW, DROP_X + (CARD_STEP - out_slide) - 4, BELT_CARD_Y - 4, CARD_W + 8, CARD_H + 8, 2);
    }
}

def tile_rect_x(i : Int) : Int {
    return TILE_X0 + (i % 5) * TILE_STEP_X;
}

def tile_rect_y(i : Int) : Int {
    return TILE_Y0 + (i / 5) * TILE_STEP_Y;
}

def draw_tiles() : Unit {
    for (i in 0:cur().tiles) {
        val x = tile_rect_x(i);
        val y = tile_rect_y(i);
        if (tile_used[i]) {
            draw.fill_rect(screen, rgb(198, 158, 108), x, y, TILE_W, TILE_H);
            draw.rect(screen, rgb(120, 88, 54), x, y, TILE_W, TILE_H, 2);
            font.draw_centered(screen, f18, "%d" % (tile_val[i],), ink(), x + TILE_W / 2, y + TILE_H / 2 + 4);
        } else {
            draw.fill_rect(screen, rgb(84, 76, 66), x, y, TILE_W, TILE_H);
            draw.rect(screen, rgb(60, 54, 46), x, y, TILE_W, TILE_H, 2);
        }
        font.draw(screen, f14, "%d" % (i,), rgba(255, 255, 255, 120), x + 4, y + 2);
        if (pending and op_has_tile(pend_op) and arg_tile(pend_arg) == i) {
            draw.rect(screen, YELLOW, x - 3, y - 3, TILE_W + 6, TILE_H + 6, 3);
        }
    }
}

def draw_worker() : Unit {
    val swing = 3 if (time.get_ticks() / 120) % 2 == 0 else -3;
    draw.ellipse(screen, rgba(0, 0, 0, 60), wx, wy + 2, 16, 5, 0);
    draw.line(screen, ink(), wx - 4, wy - 12, wx - 4 + swing, wy, 3);
    draw.line(screen, ink(), wx + 4, wy - 12, wx + 4 - swing, wy, 3);
    draw.fill_rect(screen, rgb(52, 60, 92), wx - 9, wy - 32, 18, 22);
    draw.rect(screen, rgb(38, 44, 70), wx - 9, wy - 32, 18, 22, 2);
    draw.circle(screen, rgb(240, 205, 170), wx, wy - 38, 7, 0);
    draw.fill_rect(screen, rgb(150, 60, 60), wx - 9, wy - 20, 18, 7);
    # held cards: left hand keeps the ink border, right hand a blue one
    if (hand_used[0] and hand_used[1]) {
        draw_card(wx - 29, wy - 68, hand_val[0], 26, 20, ink());
        draw_card(wx + 3, wy - 68, hand_val[1], 26, 20, rgb(52, 96, 160));
    } else {
        if (hand_used[0]) {
            draw_card(wx - 13, wy - 68, hand_val[0], 26, 20, ink());
        }
        if (hand_used[1]) {
            draw_card(wx - 13, wy - 68, hand_val[1], 26, 20, rgb(52, 96, 160));
        }
    }
}

def button_label_run() : String {
    return L("停止", "STOP") if mode == MODE_RUN else L("运行", "RUN");
}

def top_buttons() : Array[Btn] {
    return [Btn(608, 56, 66, 28, 100, button_label_run()),
            Btn(678, 56, 54, 28, 101, L("单步", "STEP")),
            Btn(736, 56, 62, 28, 102, SPEED_NAMES[speed_idx]),
            Btn(802, 56, 44, 28, 103, L("复位", "RST")),
            Btn(850, 56, 44, 28, 104, L("清空", "CLR")),
            Btn(898, 56, 24, 28, 105, "<"),
            Btn(926, 56, 24, 28, 106, ">")];
}

def draw_button(b : Btn) : Unit {
    draw.fill_rect(screen, rgb(58, 74, 96), b.x, b.y, b.w, b.h);
    draw.rect(screen, rgb(96, 118, 148), b.x, b.y, b.w, b.h, 2);
    font.draw_centered(screen, f14, b.label, rgb(228, 238, 250), b.x + b.w / 2, b.y + b.h / 2);
}

def jump_label_text(arg : Int) : String {
    if (arg_target(arg) < prog_len and label_of[arg_target(arg)] > 0) {
        return LABELS[label_of[arg_target(arg)] - 1];
    }
    return "%d" % (arg_target(arg),);
}

def operand_text(op : Int, arg : Int) : String {
    if (op == OP_CALL) {
        return "T" + "%d" % (arg + 1,);
    }
    if (op == OP_INBOX or op == OP_OUTBOX) {
        if (dual_mode()) {
            return hand_name(arg & 1);
        }
        return "";
    }
    if (op_has_tile(op)) {
        var text = "%d" % (arg_tile(arg),);
        if (dual_mode()) {
            text = text + " " + hand_name((arg >> 4) & 1);
        }
        return text;
    }
    if (op == OP_JUMP) {
        return jump_label_text(arg);
    }
    if (op == OP_JUMPZ or op == OP_JUMPN) {
        var text = jump_label_text(arg);
        if (dual_mode()) {
            text = text + " " + hand_name((arg >> 7) & 1);
        }
        return text;
    }
    return "";
}

def op_supports_hand(op : Int) : Bool {
    return op == OP_INBOX or op == OP_OUTBOX or op_has_tile(op) or op == OP_JUMPZ or op == OP_JUMPN;
}

def draw_program() : Unit {
    font.draw(screen, f14,
              L("程序 ", "program ") + "%d" % (prog_len,) + L(" 行 · 达标 ", " lines - par ")
              + "%d" % (size_par[cur_level],),
              rgb(200, 210, 224), 608, 92);
    draw.rect(screen, rgb(96, 118, 148), 928, 90, 24, 20, 1);
    font.draw_centered(screen, f14, "?", rgb(200, 210, 224), 940, 100);
    for (row in 0:PROG_ROWS) {
        val li = pscroll + row;
        if (li >= prog_len) {
            if (li == 0 and prog_len == 0) {
                font.draw(screen, f14, L("（空）点击下方指令栏添加", "(empty) pick instructions below"),
                          rgba(255, 255, 255, 110), 612, PROG_Y0 + 4);
            }
            return unit;
        }
        val y = PROG_Y0 + row * PROG_ROW_H;
        if (li == cursor and mode == MODE_EDIT) {
            draw.fill_rect(screen, rgb(64, 84, 60), 606, y, 348, PROG_ROW_H);
            draw.rect(screen, rgb(150, 200, 120), 606, y, 348, PROG_ROW_H, 2);
        }
        if ((mode == MODE_RUN or mode == MODE_STEP) and li == pc) {
            draw.fill_rect(screen, rgba(90, 130, 210, 90), 606, y, 348, PROG_ROW_H);
        }
        var color = rgb(226, 232, 240);
        if (op_is_jump(program[li].op)) {
            color = rgb(255, 214, 140);
        }
        if (op_has_tile(program[li].op)) {
            color = rgb(180, 230, 200);
        }
        if (program[li].op == OP_CALL) {
            color = rgb(214, 180, 255);
        }
        font.draw(screen, f14, "%d" % (li,), rgba(255, 255, 255, 90), 612, y + 4);
        if (label_of[li] > 0) {
            font.draw(screen, f14, LABELS[label_of[li] - 1] + ":", rgb(255, 170, 90), 640, y + 4);
        }
        font.draw(screen, f14, OP_NAMES[program[li].op], color, 668, y + 4);
        val op = program[li].op;
        val operand = operand_text(op, program[li].arg);
        val selected = li == cursor and mode == MODE_EDIT;
        if (operand != "" or selected) {
            if (selected) {
                if (dual_mode() and op_supports_hand(op)) {
                    font.draw(screen, f14, hand_name(decode_hand(op, program[li].arg)), rgb(255, 170, 90), 772, y + 4);
                }
                if (operand != "") {
                    font.draw(screen, f14, "-", rgb(255, 170, 90), 792, y + 4);
                    font.draw(screen, f14, operand, WHITE, 806, y + 4);
                    font.draw(screen, f14, "+", rgb(255, 170, 90), 846, y + 4);
                }
            } else {
                if (operand != "") {
                    font.draw(screen, f14, operand, rgba(255, 255, 255, 200), 806, y + 4);
                }
            }
        }
        font.draw(screen, f14, "x", rgba(255, 120, 120, 160), 936, y + 4);
    }
}

def draw_palette() : Unit {
    for (k in 0:palette_count) {
        val op = palette_ops[k];
        val x = PAL_X0 + (k % 3) * PAL_STEP_X;
        val y = PAL_Y0 + (k / 3) * PAL_STEP_Y;
        draw.fill_rect(screen, rgb(52, 66, 86), x, y, PAL_W, PAL_H);
        draw.rect(screen, rgb(96, 118, 148), x, y, PAL_W, PAL_H, 2);
        font.draw(screen, f14, OP_KEYS[op], rgb(255, 190, 90), x + 6, y + 7);
        var suffix = "";
        if (op_has_tile(op)) {
            suffix = " n";
        }
        if (op_is_jump(op)) {
            suffix = " x";
        }
        font.draw(screen, f14, OP_NAMES[op] + suffix, rgb(226, 232, 240), x + 24, y + 7);
    }
}

def draw_status() : Unit {
    var mode_text = L("编辑", "EDIT");
    if (mode == MODE_RUN) {
        mode_text = L("运行中", "RUN");
    }
    if (mode == MODE_STEP) {
        mode_text = L("单步", "STEP");
    }
    if (mode == MODE_DONE) {
        mode_text = L("结束", "DONE");
    }
    font.draw(screen, f14,
              L("尺寸 ", "size ") + "%d" % (prog_len,) + "/" + "%d" % (size_par[cur_level],)
              + L("  步数 ", "  steps ") + "%d" % (steps,) + "/" + "%d" % (step_par[cur_level],)
              + "  " + mode_text,
              rgb(200, 210, 224), 608, STATUS_Y);
}

def draw_top() : Unit {
    font.draw(screen, f18, L("人力资源机器", "Human Resource Machine") + "  " + "%d" % (cur_level + 1,)
              + "/" + "%d" % (LEVEL_COUNT,) + " " + cur().title, WHITE, 12, 13);
    font.draw(screen, f14, cur().brief, rgba(255, 255, 255, 190), 320, 16);
}

def draw_result_overlay() : Unit {
    draw.fill_rect(screen, rgba(8, 10, 16, 200), 0, 0, WIDTH, HEIGHT);
    val bw = 560;
    val bh = 230;
    val bx = WIDTH / 2 - bw / 2;
    val by = HEIGHT / 2 - bh / 2;
    draw.fill_rect(screen, rgb(30, 36, 48), bx, by, bw, bh);
    val border = GREEN if result_ok else RED;
    draw.rect(screen, border, bx, by, bw, bh, 3);
    if (result_ok) {
        font.draw_centered(screen, f28, L("过关！", "PASSED!"), rgb(140, 240, 150), WIDTH / 2, by + 44);
    } else {
        font.draw_centered(screen, f28, L("老板不高兴", "FAILED"), rgb(255, 120, 110), WIDTH / 2, by + 44);
    }
    font.draw_centered(screen, f18, result_msg, rgb(230, 232, 238), WIDTH / 2, by + 92);
    font.draw_centered(screen, f14,
                       L("尺寸 ", "size ") + "%d" % (prog_len,) + "/" + "%d" % (size_par[cur_level],)
                       + L("  ·  步数 ", "  -  steps ") + "%d" % (steps,) + "/" + "%d" % (step_par[cur_level],),
                       rgb(180, 190, 205), WIDTH / 2, by + 126);
    font.draw_centered(screen, f14, L("Enter 返回编辑 · N 下一关", "Enter resume / N next level"),
                       rgba(255, 255, 255, 160), WIDTH / 2, by + 168);
}

def draw_tools() : Unit {
    draw_button(Btn(608, TOOL_Y, 104, 30, 210, L("存为工具", "SAVE TOOL")));
    draw_button(Btn(912, TOOL_Y, 46, 30, 211, L("删工具", "DEL")));
    for (i in 0:TOOLS_MAX) {
        val b = tool_slot_rect(i);
        if (i < tool_count) {
            draw.fill_rect(screen, rgb(72, 56, 96), b.x, b.y, b.w, b.h);
            draw.rect(screen, rgb(140, 110, 190), b.x, b.y, b.w, b.h, 2);
            font.draw_centered(screen, f14, "T" + "%d" % (i + 1,) + "·" + "%d" % (tool_len[i],),
                               rgb(228, 214, 255), b.x + b.w / 2, b.y + b.h / 2);
        } else {
            draw.fill_rect(screen, rgb(38, 44, 56), b.x, b.y, b.w, b.h);
            draw.rect(screen, rgb(66, 76, 92), b.x, b.y, b.w, b.h, 2);
            font.draw_centered(screen, f14, "T" + "%d" % (i + 1,), rgba(255, 255, 255, 60),
                               b.x + b.w / 2, b.y + b.h / 2);
        }
    }
}

def draw_toast() : Unit {
    if (toast_msg != "" and time.get_ticks() < toast_until) {
        font.draw(screen, f14, toast_msg, rgb(255, 200, 120), 608, TOAST_Y);
    }
}

def draw_help_overlay() : Unit {
    draw.fill_rect(screen, rgba(8, 10, 16, 210), 0, 0, WIDTH, HEIGHT);
    val bw = 800;
    val bh = 580;
    val bx = WIDTH / 2 - bw / 2;
    val by = HEIGHT / 2 - bh / 2;
    draw.fill_rect(screen, rgb(30, 36, 48), bx, by, bw, bh);
    draw.rect(screen, rgb(120, 130, 150), bx, by, bw, bh, 3);
    font.draw_centered(screen, f28, L("帮助", "HELP"), WHITE, WIDTH / 2, by + 30);
    val lines = [L("编辑：↑↓ 选行 · 点击指令栏或热键插入 · Backspace 删除行", "edit: arrows select - palette/hotkey inserts - backspace deletes"),
                 L("      ←→ 修改操作数 · 点击行的 - / + 也可以", "left/right changes the operand, or click - / + on the row"),
                 L("双手：第 19 关起有左右手 · Shift+←→ 或点 L/R 切换指令用哪只手", "hands: from level 19 - shift+arrows or click L/R picks the hand"),
                 L("运行：Enter 运行/停止 · Space 单步 · V 速度 · R 复位", "run: enter run/stop - space steps - V speed - R reset"),
                 L("关卡：N 下一关 · P 上一关", "levels: N next - P previous"),
                 L("工具：写好程序点「存为工具」→ CALL 调用，工具结束自动返回", "tools: SAVE TOOL stores the program; CALL runs it and returns"),
                 L("      工具内不能再 CALL · 右键工具按钮删除 · 热键 F 插入 CALL", "no CALL inside tools - right-click removes - hotkey F inserts CALL"),
                 "",
                 "INBOX       " + L("从收件槽拿下一个数", "take next value from the inbox"),
                 "OUTBOX      " + L("把手里的数放进发件槽", "drop the held value into the outbox"),
                 "COPYFROM n  " + L("复制地砖 n 上的数到手里", "copy tile n into hands"),
                 "COPYTO n    " + L("把手里的数存到地砖 n", "store hands into tile n"),
                 "ADD n       " + L("手里的数加上地砖 n", "add tile n to hands"),
                 "SUB n       " + L("手里的数减去地砖 n", "subtract tile n from hands"),
                 "BUMPUP n    " + L("地砖 n 加 1 并拿在手里", "tile n +1, result into hands"),
                 "BUMPDN n    " + L("地砖 n 减 1 并拿在手里", "tile n -1, result into hands"),
                 "JUMP x      " + L("跳到标签 x", "jump to label x"),
                 "JUMPZ x     " + L("手里是 0 时跳到 x", "jump to x when hands are zero"),
                 "JUMPN x     " + L("手里是负数时跳到 x", "jump to x when hands are negative"),
                 "CALL T      " + L("调用装备栏里的工具 T，结束后回到下一行", "run tool T, then continue on the next line")];
    for (i in 0:lines.length()) {
        font.draw(screen, f14, lines[i], rgb(220, 226, 236), bx + 24, by + 64 + i * 23);
    }
    font.draw_centered(screen, f14, L("按 H 或 Esc 关闭", "press H or esc to close"),
                       rgba(255, 255, 255, 150), WIDTH / 2, by + bh - 26);
}

def render() : Unit {
    screen.blit(bg, 0, 0);
    draw_belts();
    draw_inbox();
    draw_outbox();
    draw_tiles();
    draw_worker();
    # right panel
    val buttons = top_buttons();
    for (i in 0:buttons.length()) {
        draw_button(buttons[i]);
    }
    draw_program();
    draw_status();
    draw_palette();
    draw_tools();
    draw_toast();
    draw_top();
    if (prog_len == 0 and mode == MODE_EDIT and not show_help) {
        font.draw_centered(screen, f18, L("从右侧指令栏挑选指令，组装你的程序 →", "Pick instructions on the right to build your program"),
                           rgba(40, 34, 26, 200), PANEL_X / 2, 360);
    }
    if (mode == MODE_DONE and not show_help) {
        draw_result_overlay();
    }
    if (show_help) {
        draw_help_overlay();
    }
}

# ---------------------------------------------------------------- input

def hit_btn(x : Int, y : Int, b : Btn) : Bool {
    return b.x <= x and x < b.x + b.w and b.y <= y and y < b.y + b.h;
}

def on_mouse(x : Int, y : Int) : Unit {
    if (show_help) {
        show_help = false;
        return unit;
    }
    if (mode == MODE_DONE) {
        dismiss_done();
        return unit;
    }
    val buttons = top_buttons();
    for (i in 0:buttons.length()) {
        if (hit_btn(x, y, buttons[i])) {
            if (buttons[i].id == 100) {
                if (mode == MODE_RUN) {
                    do_stop();
                } else {
                    if (prog_len > 0) {
                        do_run();
                    }
                }
            }
            if (buttons[i].id == 101) {
                do_step();
            }
            if (buttons[i].id == 102) {
                speed_idx += 1;
                if (speed_idx >= 5) {
                    speed_idx = 0;
                }
            }
            if (buttons[i].id == 103) {
                do_stop();
            }
            if (buttons[i].id == 104) {
                clear_program();
            }
            if (buttons[i].id == 105) {
                load_level(cur_level - 1);
            }
            if (buttons[i].id == 106) {
                load_level(cur_level + 1);
            }
            return unit;
        }
    }
    if (928 <= x and x < 952 and 90 <= y and y < 110) {
        show_help = not show_help;
        return unit;
    }
    # tool belt
    if (TOOL_Y <= y and y < TOOL_Y + 30) {
        if (608 <= x and x < 712) {
            save_tool();
            return unit;
        }
        if (912 <= x and x < 958) {
            delete_tool(tool_count - 1);
            return unit;
        }
        for (i in 0:TOOLS_MAX) {
            val b = tool_slot_rect(i);
            if (hit_btn(x, y, b)) {
                if (i < tool_count and mode == MODE_EDIT) {
                    insert_instr(OP_CALL);
                    program[cursor] = I(OP_CALL, i);
                }
                return unit;
            }
        }
        return unit;
    }
    if (PAL_X0 <= x and x < PAL_X0 + 3 * PAL_STEP_X and PAL_Y0 <= y and y < PAL_Y0 + 4 * PAL_STEP_Y) {
        val col = (x - PAL_X0) / PAL_STEP_X;
        val row = (y - PAL_Y0) / PAL_STEP_Y;
        val k = row * 3 + col;
        if (k < palette_count) {
            insert_instr(palette_ops[k]);
        }
        return unit;
    }
    if (PROG_Y0 <= y and y < PROG_Y0 + PROG_ROWS * PROG_ROW_H and PANEL_X <= x) {
        val row = (y - PROG_Y0) / PROG_ROW_H;
        val li = pscroll + row;
        if (li >= prog_len) {
            return unit;
        }
        if (930 <= x and mode == MODE_EDIT) {
            cursor = li;
            delete_instr();
            return unit;
        }
        if (li == cursor and mode == MODE_EDIT) {
            val op = program[li].op;
            if (dual_mode() and op_supports_hand(op) and 766 <= x and x < 790) {
                bump_operand(1, true);
                return unit;
            }
            if ((op_has_tile(op) or op_is_jump(op) or op == OP_CALL
                    or ((op == OP_INBOX or op == OP_OUTBOX) and dual_mode()))) {
                if (790 <= x and x < 800) {
                    bump_operand(-1, false);
                    return unit;
                }
                if (800 <= x and x < 858) {
                    bump_operand(1, false);
                    return unit;
                }
            }
        }
        cursor = li;
        clamp_view();
        return unit;
    }
}

def on_mouse_right(x : Int, y : Int) : Unit {
    if (show_help or mode != MODE_EDIT) {
        return unit;
    }
    if (TOOL_Y <= y and y < TOOL_Y + 30) {
        for (i in 0:TOOLS_MAX) {
            if (hit_btn(x, y, tool_slot_rect(i))) {
                delete_tool(i);
                return unit;
            }
        }
    }
}

def on_key(code : Int, shift : Bool) : Unit {
    if (show_help) {
        if (code == key.K_H or code == key.K_ESCAPE) {
            show_help = false;
        }
        return unit;
    }
    # level switching and help work in every mode
    if (code == key.K_N) {
        load_level(cur_level + 1);
        return unit;
    }
    if (code == key.K_P) {
        load_level(cur_level - 1);
        return unit;
    }
    if (code == key.K_H) {
        show_help = true;
        return unit;
    }
    if (mode == MODE_DONE) {
        if (code == key.K_RETURN or code == key.K_R or code == key.K_SPACE) {
            dismiss_done();
        }
        return unit;
    }
    if (code == key.K_RETURN) {
        if (mode == MODE_RUN) {
            do_stop();
        } else {
            if (mode == MODE_EDIT and prog_len > 0) {
                do_run();
            } else {
                if (mode == MODE_STEP) {
                    do_stop();
                }
            }
        }
        return unit;
    }
    if (code == key.K_SPACE) {
        do_step();
        return unit;
    }
    if (code == key.K_R) {
        do_stop();
        return unit;
    }
    if (code == key.K_V) {
        speed_idx += 1;
        if (speed_idx >= 5) {
            speed_idx = 0;
        }
        return unit;
    }
    if (mode != MODE_EDIT) {
        return unit;
    }
    if (code == key.K_UP) {
        cursor = cursor - 1;
        if (cursor < 0) {
            cursor = 0;
        }
        clamp_view();
        return unit;
    }
    if (code == key.K_DOWN) {
        cursor += 1;
        if (cursor >= prog_len) {
            cursor = prog_len - 1;
        }
        if (cursor < 0) {
            cursor = 0;
        }
        clamp_view();
        return unit;
    }
    if (code == key.K_LEFT) {
        bump_operand(-1, shift);
        return unit;
    }
    if (code == key.K_RIGHT) {
        bump_operand(1, shift);
        return unit;
    }
    if (code == key.K_BACKSPACE or code == key.K_DELETE) {
        delete_instr();
        return unit;
    }
    val hotkeys = [key.K_I, key.K_O, key.K_C, key.K_T, key.K_A, key.K_S,
                   key.K_U, key.K_D, key.K_J, key.K_Z, key.K_M];
    for (op in 0:OP_COUNT) {
        if (code == hotkeys[op] and cur().allowed[op]) {
            insert_instr(op);
            return unit;
        }
    }
    if (code == key.K_F and tool_count > 0) {
        insert_instr(OP_CALL);
        return unit;
    }
}

# ---------------------------------------------------------------- main loop

build_background();
val clock = time.clock(60);
var running : Bool = true;
var frames : Int = 0;
var autoplay_failures : Int = 0;
var autoplay_done : Bool = false;

while (running) {
    val events = event.get();
    for (i in 0:events.length()) {
        val ev = events[i];
        if (event.is_quit(ev) or event.is_key(ev, key.K_ESCAPE)) {
            running = false;
        }
        if (not autoplay and event.is_key_down(ev) and not ev.repeat) {
            on_key(ev.key, (ev.mod & key.MOD_SHIFT) != 0);
        }
        if (not autoplay and event.is_mouse_down(ev) and ev.button == 1) {
            on_mouse(ev.x, ev.y);
        }
        if (not autoplay and event.is_mouse_down(ev) and ev.button == 3) {
            on_mouse_right(ev.x, ev.y);
        }
        if (not autoplay and event.is_mouse_wheel(ev)) {
            if (ev.wheel_y > 0) {
                pscroll = pscroll - 3;
            } else {
                pscroll += 3;
            }
            if (pscroll < 0) {
                pscroll = 0;
            }
            var max_scroll = prog_len - PROG_ROWS;
            if (max_scroll < 0) {
                max_scroll = 0;
            }
            if (pscroll > max_scroll) {
                pscroll = max_scroll;
            }
        }
    }

    if ((autoplay or demo) and not autoplay_done) {
        if (mode == MODE_RUN) {
            if (autoplay) {
                var budget = 400;
                while (budget > 0 and mode == MODE_RUN) {
                    step_engine();
                    budget = budget - 1;
                }
            } else {
                update_run();
            }
        }
        if (mode == MODE_DONE and demo) {
            autoplay_done = true;
            running = false;
        }
        if (mode == MODE_DONE and not demo) {
            var tag = "PASS";
            if (not result_ok) {
                tag = "FAIL";
                autoplay_failures += 1;
            }
            print("hrm: level " + "%d" % (cur_level + 1,) + "/" + "%d" % (LEVEL_COUNT,) + " " + cur().title + " " + tag
                  + "  size " + "%d" % (prog_len,) + "/" + "%d" % (size_par[cur_level],)
                  + "  steps " + "%d" % (steps,) + "/" + "%d" % (step_par[cur_level],));
            if (not result_ok) {
                print("hrm:   " + result_msg);
            }
            if (cur_level + 1 < LEVEL_COUNT) {
                load_level(cur_level + 1);
                load_ref_program();
                do_run();
            } else {
                autoplay_done = true;
                running = false;
            }
        }
    } else {
        if (not autoplay) {
            update_run();
        }
    }

    if (inbox_slide > 0) {
        inbox_slide = inbox_slide - 5;
        if (inbox_slide < 0) {
            inbox_slide = 0;
        }
    }
    if (out_slide > 0) {
        out_slide = out_slide - 5;
        if (out_slide < 0) {
            out_slide = 0;
        }
    }
    render();
    display.flip();
    frames += 1;
    if (frame_limit > 0 and frame_limit <= frames) {
        running = false;
    }
    if (not autoplay) {
        clock.tick();
    }
}

if (autoplay) {
    if (autoplay_failures == 0) {
        print("hrm: autoplay OK - all " + "%d" % (LEVEL_COUNT,) + " reference solutions passed");
    } else {
        print("hrm: autoplay FAILED - " + "%d" % (autoplay_failures,) + " level(s) broken");
    }
}
if (screenshot != "") {
    screen.save(screenshot);
}
font.destroy(f14);
font.destroy(f18);
font.destroy(f28);
display.quit();
if (autoplay and autoplay_failures > 0) {
    process.exit(1);
}
