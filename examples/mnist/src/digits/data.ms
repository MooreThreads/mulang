module digits.data;

import std.fs as fs;
import std.string as str;
import digits.util as util;
from std.tensor import F64, zeros;

export record Dataset {
    features : Tensor[F64, _, 784],
    labels : Array[Int],
    count : Int
}
export record Image { label : Int, pixels : Array[Int] }

# External string calls currently copy their arguments. Extract rows from
# bounded blocks, so parsing a pixel never passes the whole CSV to native code.
export record Lines {
    text : String, length : Int, var position : Int,
    var block : String, var block_length : Int, var cursor : Int
}
implement Lines {
    def next(var self : Self, maximum : Int) : String {
        var result = ""; var complete = false;
        while (not complete) {
            if (self.cursor == self.block_length) {
                if (self.position == self.length) { return result; }
                var count = self.length-self.position;
                if (count > 262144) { count = 262144; }
                self.block = str.substring(self.text, self.position, count);
                self.position += count; self.block_length = count; self.cursor = 0;
            }
            val end = str.index_of_from(self.block, "\n", self.cursor);
            if (end >= 0) {
                result = result + str.substring(self.block, self.cursor, end-self.cursor);
                self.cursor = end+1; complete = true;
            } else {
                result = result + str.substring(self.block, self.cursor, self.block_length-self.cursor);
                self.cursor = self.block_length;
            }
            if (str.length(result) > maximum) { util.fail("input row is too long"); }
        }
        return result;
    }
    def remaining(self : Self) : Bool { return self.cursor < self.block_length or self.position < self.length; }
}

export def line_reader(text : String) : Lines { return Lines(text, str.length(text), 0, "", 0, 0); }

record Csv { text : String, length : Int, path : String, var position : Int, line : Int }
implement Csv {
    def error(self : Self, message : String) : Unit {
        util.fail(self.path + ": row %d: " % (self.line,) + message);
    }
    def number(var self : Self, maximum : Int) : Int {
        var value = 0; var digits = 0; var reading = true;
        while (self.position < self.length and reading) {
            val c = str.byte_at(self.text, self.position);
            if (c >= 48 and c <= 57) {
                value = value * 10 + c - 48; digits += 1; self.position += 1;
                if (value > maximum or digits > 3) { self.error("label or pixel outside allowed range"); }
            } else { reading = false; }
        }
        if (digits == 0) { self.error("expected an integer; CSV must have no header"); }
        return value;
    }
    def row(var self : Self, pixels : Array[Int]) : Int {
        val label = self.number(9);
        for (i in 0:784) {
            if (self.position >= self.length) { self.error("expected 785 columns"); }
            if (str.byte_at(self.text, self.position) != 44) { self.error("expected 785 comma-separated columns"); }
            self.position += 1;
            pixels[i] = self.number(255);
        }
        if (self.position < self.length and str.byte_at(self.text, self.position) == 13) { self.position += 1; }
        if (self.position != self.length) { self.error("expected exactly 785 columns"); }
        return label;
    }
}

# Preserve all 784 pixels; the neural network learns its own spatial features.
export def normalize(pixels : Array[Int]) : Array[Double] {
    if (pixels.length() != 784) { util.fail("an image must contain 784 pixels"); }
    val result = new Array[Double](784, 0.0);
    for (i in 0:784) {
        if (pixels[i] < 0 or pixels[i] > 255) { util.fail("pixel outside 0..255"); }
        result[i] = cvtDouble(pixels[i])/255.0;
    }
    return result;
}

def read_csv(path : String) : String {
    if (not fs.exists(path)) { util.fail("CSV file not found: " + path); }
    return fs.read_text(path);
}

export def load(path : String, limit : Int) : Dataset {
    if (limit <= 0) { util.fail("sample limit must be positive"); }
    val text = read_csv(path);
    val length = str.length(text);
    val scan = Lines(text, length, 0, "", 0, 0); var count = 0;
    while (scan.remaining() and count < limit) { scan.next(4096); count += 1; }
    if (count == 0) { util.fail("CSV file is empty: " + path); }
    val features = zeros[F64, _, 784]([count, 784]);
    val labels = new Array[Int](count, 0);
    val pixels = new Array[Int](784, 0);
    val rows = Lines(text, length, 0, "", 0, 0);
    for (i in 0:count) {
        val row = rows.next(4096);
        val reader = Csv(row, str.length(row), path, 0, i+1);
        labels[i] = reader.row(pixels);
        features.set_row(i, normalize(pixels));
    }
    return Dataset(features, labels, count);
}

export def input(dataset : Dataset, index : Int) : Array[Double] {
    if (index < 0 or index >= dataset.count) { util.fail("sample index out of range"); }
    return dataset.features.slice_rows(index, 1).to_array();
}

export def image(path : String, index : Int) : Image {
    if (index < 0) { util.fail("sample index must be nonnegative"); }
    val text = read_csv(path); val rows = Lines(text, str.length(text), 0, "", 0, 0);
    for (i in 0:index) {
        if (not rows.remaining()) { util.fail("sample index out of range"); }
        rows.next(4096);
    }
    if (not rows.remaining()) { util.fail("sample index out of range"); }
    val row = rows.next(4096);
    val pixels = new Array[Int](784, 0);
    val reader = Csv(row, str.length(row), path, 0, index+1);
    return Image(reader.row(pixels), pixels);
}

export def render(pixels : Array[Int]) : String {
    val palette = " .:-=+*#%@"; var result = "";
    for (row in 0:28) {
        for (column in 0:28) {
            val level = pixels[row*28+column]*9/255;
            result = result + str.substring(palette, level, 1);
        }
        result = result + "\n";
    }
    return result;
}
