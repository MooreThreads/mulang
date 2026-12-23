module new_compiler.image_cache;

# Serialization for the VM bytecode image. A stdlib snapshot stores this
# structure once so later compiles can start from its pools and code objects
# instead of emitting stdlib declarations again.

import new_compiler.bytecode as bc;
import new_parser.cache_format as cache;
import new_parser.ast as ast;
import new_parser.type_support as support;
import std.string as str;
import std.debug as debug;

val IMAGE_MAGIC : String = "MLIM";
val IMAGE_VERSION : Int = 3;

export record CachedImage {
    ok : Bool,
    image : bc.Image
}

def empty_image() : bc.Image {
    return bc.image();
}

export def serialize(image : bc.Image) : String {
    val output = cache.builder();
    output.append(IMAGE_MAGIC); output.u32(IMAGE_VERSION);
    cache.write_table(output, image.strings);
    cache.write_arena(output, image.constants);
    cache.write_arena(output, image.globals);
    cache.write_arena(output, image.lists);
    cache.write_arena(output, image.types);
    cache.write_arena(output, image.externs);
    output.u64(image.code_count);
    output.u64(image.next_code);
    output.u64(image.entry_code);
    output.u64(image.minor);
    for (i in 0:image.code_count) {
        val code = image.codes[i];
        output.u64(code.id); output.text(code.name);
        output.u64(code.flags); output.u64(code.registers);
        output.u64(code.params); output.u64(code.captures); output.u64(code.max_args);
        output.u64(code.constants.length());
        for (j in 0:code.constants.length()) { output.u64(code.constants[j]); }
        output.text(code.instructions);
    }
    return output.bytes();
}

export def deserialize(data : String) : CachedImage {
    val input = cache.reader(data);
    if (input.take(4) != IMAGE_MAGIC or input.u32() != IMAGE_VERSION) {
        return CachedImage(false, empty_image());
    }
    val strings = cache.read_table(input); debug.mark("image strings");
    val constants = cache.read_arena_unchecked(input); debug.mark("image constants");
    val globals = cache.read_arena_unchecked(input); debug.mark("image globals");
    val lists = cache.read_arena_unchecked(input); debug.mark("image lists");
    val types = cache.read_arena_unchecked(input); debug.mark("image types");
    val externs = cache.read_arena_unchecked(input); debug.mark("image externs");
    val code_count = input.u64(); debug.mark("image code_count "+("%d" % (code_count,)));
    val next_code = input.u64();
    val entry_code = input.u64();
    val minor = input.u64();
    if (not input.ok or code_count < 0 or 4000000 < code_count or next_code < 0 or entry_code < 0) {
        return CachedImage(false, empty_image());
    }
    val codes = new Array[bc.Code](code_count, bc.empty_code());
    for (i in 0:code_count) {
        val id = input.u64(); val name = input.text_value();
        val flags = input.u64(); val registers = input.u64();
        val params = input.u64(); val captures = input.u64(); val max_args = input.u64();
        val constant_count = input.u64();
        if (not input.ok or constant_count < 0 or 1000000 < constant_count) {
            return CachedImage(false, empty_image());
        }
        val code_constants = new Array[Int](constant_count, 0);
        for (j in 0:constant_count) { code_constants[j] = input.u64(); }
        val instructions = input.text_value();
        if (not input.ok) { return CachedImage(false, empty_image()); }
        codes[i] = bc.Code(id,name,flags,registers,params,captures,max_args,code_constants,instructions);
    }
    if (not input.ok or not input.at_end()) {
        return CachedImage(false, empty_image());
    }
    return CachedImage(true, bc.Image(strings,constants,globals,lists,types,externs,codes,code_count,next_code,entry_code,"",minor));
}
