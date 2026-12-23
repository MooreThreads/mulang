module new_compiler.source_fingerprint;

# Cache fingerprints describe the exact inputs consumed by the linker. Warm
# validation reads bytes and repeats resolution, without parsing source trees.
import std.fs as fs;
import std.string as str;
import new_parser.cache_format as cache;
import new_parser.link_support as support;
import new_parser.linker as linker;

export def digest(value : String) : String {
    # Two independent 64-bit accumulators plus byte length. This is a content
    # cache fingerprint, not a cryptographic signature for artifact signing.
    var first = -3750763034362895579;
    var second = 5381;
    for (i in 0:str.length(value)) {
        val byte = str.byte_at(value, i);
        first = (first ^ byte) * 1099511628211;
        second = (second * 33) ^ byte;
    }
    return "%d-%d-%d" % (str.length(value), first, second);
}

export def root_path(root : String) : String {
    if (root == "") { return fs.absolute("."); }
    return fs.absolute(root);
}

export def resolve(name : String, roots : Array[String]) : String {
    val relative = support.join(support.split(name, "."), "/") + ".ms";
    for (i in 0:roots.length()) {
        val path = support.concat(roots[i], relative);
        if (fs.exists(path)) { return fs.absolute(path); }
    }
    return "";
}

export def manifest(inputs : Array[linker.SourceInput], key : String) : String {
    val output = cache.builder();
    output.append("MLFP"); output.u32(1); output.text(key);
    output.u64(inputs.length());
    for (i in 0:inputs.length()) {
        val item = inputs[i];
        output.text(item.name); output.text(fs.absolute(item.path));
        output.text(digest(item.source));
        output.u64(item.roots.length());
        for (j in 0:item.roots.length()) { output.text(root_path(item.roots[j])); }
    }
    return output.bytes();
}

export def matches(data : String, key : String) : Bool {
    val input = cache.reader(data);
    if (input.take(4) != "MLFP" or input.u32() != 1 or input.text_value() != key) { return false; }
    val count = input.u64();
    if (not input.ok or count <= 0 or 100000 < count) { return false; }
    for (i in 0:count) {
        val name = input.text_value(); val path = input.text_value(); val fingerprint = input.text_value();
        val root_count = input.u64();
        if (not input.ok or root_count <= 0 or 100000 < root_count) { return false; }
        val roots = new Array[String](root_count, "");
        for (j in 0:roots.length()) { roots[j] = input.text_value(); }
        if (not input.ok or path == "" or resolve(name, roots) != path) { return false; }
        if (not fs.exists(path) or digest(fs.read_text(path)) != fingerprint) { return false; }
    }
    return input.ok and input.at_end();
}
