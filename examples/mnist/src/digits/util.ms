module digits.util;

import std.io as io;
import std.process as process;
import std.string as str;

export def fail(message : String) : Unit {
    io.write_error("mnist: " + message + "\n");
    process.exit(1);
}

export def natural(text : String, maximum : Int) : Int {
    if (text == "") { fail("expected a nonnegative integer"); }
    var value = 0;
    for (i in 0:str.length(text)) {
        val digit = str.byte_at(text, i) - 48;
        if (digit < 0 or digit > 9 or value > (maximum - digit) / 10) {
            fail("integer outside the allowed range: " + text);
        }
        value = value * 10 + digit;
    }
    if (value > maximum) { fail("integer outside the allowed range: " + text); }
    return value;
}

record Frame { text : String, var position : Int }
implement Frame {
    def field(var self : Self) : String {
        val end = str.index_of_from(self.text, "\n", self.position);
        if (end < 0) { fail("invalid argument framing"); }
        val count = natural(str.substring(self.text, self.position, end-self.position), str.length(self.text));
        self.position = end + 1;
        if (count > str.length(self.text)-self.position) { fail("invalid argument framing"); }
        val result = str.substring(self.text, self.position, count);
        self.position += count;
        return result;
    }
}

export def arguments() : Array[String] {
    val text = process.arguments();
    val input = Frame(text, 0);
    val count = natural(input.field(), str.length(text));
    val result = new Array[String](count);
    for (i in 0:count) { result[i] = input.field(); }
    if (input.position != str.length(text)) { fail("invalid argument framing"); }
    return result;
}

export def lines(text : String) : Array[String] {
    var count = 0; var position = 0;
    while (position < str.length(text)) {
        count += 1;
        val end = str.index_of_from(text, "\n", position);
        if (end < 0) { position = str.length(text); } else { position = end + 1; }
    }
    val result = new Array[String](count); position = 0;
    for (i in 0:count) {
        var end = str.index_of_from(text, "\n", position);
        if (end < 0) { end = str.length(text); }
        result[i] = str.trim(str.substring(text, position, end-position));
        position = end + 1;
    }
    return result;
}
