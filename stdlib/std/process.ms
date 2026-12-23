module std.process;

import std.string as str;

export extern def arguments() : String;
export extern def environment(name : String) : String;
export extern def working_directory() : String;
export extern def executable() : String;
export extern def temporary_file() : String;
export extern def remove_file(path : String) : Unit;
export extern def run_vm(path : String) : Int;
export extern def exit(status : Int) : Unit;
export extern def run_raw(arguments : String, directory : String, environment : String) : Int;
export extern def capture_raw(arguments : String, directory : String, environment : String) : String;

export record Output { status : Int, stdout : String, stderr : String }
record Frame { text : String, var position : Int }
implement Frame {
    def field(var self : Self) : String {
        var size = 0; var digits = 0;
        while (self.position < str.length(self.text) and str.byte_at(self.text,self.position) != 10) {
            val c = str.byte_at(self.text,self.position);
            if (c < 48 or c > 57 or size > str.length(self.text)) { exit(2); }
            size = size * 10 + c - 48; digits += 1; self.position += 1;
        }
        if (digits == 0 or self.position >= str.length(self.text)) { exit(2); }
        self.position += 1;
        if (size > str.length(self.text) - self.position) { exit(2); }
        val result = str.substring(self.text,self.position,size); self.position += size; return result;
    }
}

export def encode(values : Array[String]) : String {
    val count = "%d" % (values.length(),);
    var result = "%d\n" % (str.length(count),) + count;
    for (i in 0:values.length()) {
        result = result + "%d\n" % (str.length(values[i]),) + values[i];
    }
    return result;
}
# Environment is an alternating sequence of names and values. Unspecified
# variables are inherited. Output is inherited; no shell evaluates arguments.
export def run(arguments : Array[String], directory : String, environment : Array[String]) : Int {
    return run_raw(encode(arguments), directory, encode(environment));
}

export def capture(arguments : Array[String], directory : String, environment : Array[String]) : Output {
    val frame = Frame(capture_raw(encode(arguments),directory,encode(environment)),0);
    val encoded_status = frame.field(); var status = 0;
    for (i in 0:str.length(encoded_status)) {
        val c = str.byte_at(encoded_status,i);
        if (c < 48 or c > 57) { exit(2); }
        status = status * 10 + c - 48;
    }
    val stdout = frame.field(); val stderr = frame.field();
    if (frame.position != str.length(frame.text)) { exit(2); }
    return Output(status,stdout,stderr);
}
export def bytecode() : String { return environment("MULANG_VM_BYTECODE"); }
