module std.hash_map;

import std.list as list;
from std.list import List, Nil, Cons, Option, None, Some;

export record Entry[K, V] {
    key : K,
    value : V
}

export record HashMap[K, V] {
    buckets : Array[List[Entry[K, V]]],
    var count : Int
}

def entry_key[K, V](entry : Entry[K, V]) : K {
    return entry.key;
}

def entry_value[K, V](entry : Entry[K, V]) : V {
    return entry.value;
}

def bucket_count[K, V](map : HashMap[K, V]) : Int {
    return map.buckets.length();
}

def bucket_index[K, V](map : HashMap[K, V], key : K, hash : K -> Int) : Int {
    var index : Int = hash(key) % bucket_count[K, V](map);
    if (index < 0) {
        index = 0 - index;
    }
    return index;
}

def find_entry[K, V](entries : List[Entry[K, V]], key : K, eq : K -> K -> Bool) : Option[V] {
    match entries {
        case Nil => return None();
        case Cons { head, tail } => {
            if (eq(entry_key[K, V](head))(key)) {
                return Some(value = entry_value[K, V](head));
            }
            return find_entry[K, V](tail, key, eq);
        }
    }
}

def contains_entry[K, V](entries : List[Entry[K, V]], key : K, eq : K -> K -> Bool) : Bool {
    match find_entry[K, V](entries, key, eq) {
        case Some { value } => return true;
        case None => return false;
    }
}

def put_entry[K, V](entries : List[Entry[K, V]], key : K, value : V, eq : K -> K -> Bool) : List[Entry[K, V]] {
    match entries {
        case Nil => return Cons(head = Entry[K, V](key = key, value = value), tail = Nil());
        case Cons { head, tail } => {
            if (eq(entry_key[K, V](head))(key)) {
                return Cons(head = Entry[K, V](key = key, value = value), tail = tail);
            }
            return Cons(head = head, tail = put_entry[K, V](tail, key, value, eq));
        }
    }
}

def remove_entry[K, V](entries : List[Entry[K, V]], key : K, eq : K -> K -> Bool) : List[Entry[K, V]] {
    match entries {
        case Nil => return Nil();
        case Cons { head, tail } => {
            if (eq(entry_key[K, V](head))(key)) {
                return tail;
            }
            return Cons(head = head, tail = remove_entry[K, V](tail, key, eq));
        }
    }
}

def collect_entries[K, V](map : HashMap[K, V], index : Int) : List[Entry[K, V]] {
    if (bucket_count[K, V](map) <= index) {
        return Nil();
    }
    return list.append[Entry[K, V]](map.buckets[index], collect_entries[K, V](map, index + 1));
}

export def create[K, V](capacity : Int) : HashMap[K, V] {
    var bucket_capacity : Int = capacity;
    if (bucket_capacity < 1) {
        bucket_capacity = 1;
    }
    return HashMap[K, V](
        buckets = new Array[List[Entry[K, V]]](bucket_capacity, Nil()),
        count = 0
    );
}

export def size[K, V](map : HashMap[K, V]) : Int {
    return map.count;
}

export def get[K, V](map : HashMap[K, V], key : K, hash : K -> Int, eq : K -> K -> Bool) : Option[V] {
    return find_entry[K, V](map.buckets[bucket_index[K, V](map, key, hash)], key, eq);
}

export def contains[K, V](map : HashMap[K, V], key : K, hash : K -> Int, eq : K -> K -> Bool) : Bool {
    match get[K, V](map, key, hash, eq) {
        case Some { value } => return true;
        case None => return false;
    }
}

export def put[K, V](map : HashMap[K, V], key : K, value : V, hash : K -> Int, eq : K -> K -> Bool) : Unit {
    var index : Int = bucket_index[K, V](map, key, hash);
    var bucket : List[Entry[K, V]] = map.buckets[index];
    if (not contains_entry[K, V](bucket, key, eq)) {
        map.count = map.count + 1;
    }
    map.buckets[index] = put_entry[K, V](bucket, key, value, eq);
}

export def remove[K, V](map : HashMap[K, V], key : K, hash : K -> Int, eq : K -> K -> Bool) : Bool {
    var index : Int = bucket_index[K, V](map, key, hash);
    var bucket : List[Entry[K, V]] = map.buckets[index];
    if (contains_entry[K, V](bucket, key, eq)) {
        map.buckets[index] = remove_entry[K, V](bucket, key, eq);
        map.count = map.count - 1;
        return true;
    }
    return false;
}

export def entries[K, V](map : HashMap[K, V]) : List[Entry[K, V]] {
    return collect_entries[K, V](map, 0);
}

export def keys[K, V](map : HashMap[K, V]) : List[K] {
    return list.map[Entry[K, V], K](entries[K, V](map), entry_key[K, V]);
}

export def values[K, V](map : HashMap[K, V]) : List[V] {
    return list.map[Entry[K, V], V](entries[K, V](map), entry_value[K, V]);
}

export def fromList[K, V](entries : List[Entry[K, V]], capacity : Int, hash : K -> Int, eq : K -> K -> Bool) : HashMap[K, V] {
    var map : HashMap[K, V] = create[K, V](capacity);
    var rest : List[Entry[K, V]] = entries;
    while (true) {
        match rest {
            case Nil => return map;
            case Cons { head, tail } => {
                put[K, V](map, entry_key[K, V](head), entry_value[K, V](head), hash, eq);
                rest = tail;
            }
        }
    }
    return map;
}
