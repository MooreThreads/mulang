module std.hash;

import std.string as str;

def positive(value : Int) : Int {
    if (value < 0) {
        return 0 - value;
    }
    return value;
}

export def seed() : Int {
    return 17;
}

export def combine(seed_value : Int, value_hash : Int) : Int {
    return positive(seed_value * 31 + value_hash);
}

export def hash_int(value : Int) : Int {
    return combine(seed(), value);
}

export def hash_bool(value : Bool) : Int {
    if (value) {
        return hash_int(1);
    }
    return hash_int(0);
}

export def hash_string(value : String) : Int {
    var result : Int = seed();
    var index : Int = 0;
    while (index < str.length(value)) {
        result = combine(result, str.byte_at(value, index));
        index = index + 1;
    }
    return result;
}
