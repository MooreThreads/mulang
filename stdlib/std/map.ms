module std.map;

import std.list as list;
from std.list import List, Nil, Cons, Option, None, Some;

export record Entry[K, V] {
    key : K,
    value : V
}

export data Map[K, V] =
    Map { entries : List[Entry[K, V]] };

export def empty[K, V]() : Map[K, V] {
    return Map(entries = Nil());
}

export def singleton[K, V](key : K, value : V) : Map[K, V] {
    return Map(entries = Cons(head = Entry[K, V](key = key, value = value), tail = Nil()));
}

def entryKey[K, V](entry : Entry[K, V]) : K {
    return entry.key;
}

def entryValue[K, V](entry : Entry[K, V]) : V {
    return entry.value;
}

def findEntry[K, V](entries : List[Entry[K, V]], key : K, eq : K -> K -> Bool) : Option[V] {
    match entries {
        case Nil => return None();
        case Cons { head, tail } => {
            if (eq(entryKey[K, V](head))(key)) {
                return Some(value = entryValue[K, V](head));
            }
            return findEntry[K, V](tail, key, eq);
        }
    }
}

export def get[K, V](map : Map[K, V], key : K, eq : K -> K -> Bool) : Option[V] {
    match map {
        case Map { entries } => return findEntry[K, V](entries, key, eq);
    }
}

export def contains[K, V](map : Map[K, V], key : K, eq : K -> K -> Bool) : Bool {
    match get[K, V](map, key, eq) {
        case Some { value } => return true;
        case None => return false;
    }
}

def putEntry[K, V](entries : List[Entry[K, V]], key : K, value : V, eq : K -> K -> Bool) : List[Entry[K, V]] {
    match entries {
        case Nil => return Cons(head = Entry[K, V](key = key, value = value), tail = Nil());
        case Cons { head, tail } => {
            if (eq(entryKey[K, V](head))(key)) {
                return Cons(head = Entry[K, V](key = key, value = value), tail = tail);
            }
            return Cons(head = head, tail = putEntry[K, V](tail, key, value, eq));
        }
    }
}

export def put[K, V](map : Map[K, V], key : K, value : V, eq : K -> K -> Bool) : Map[K, V] {
    match map {
        case Map { entries } => return Map(entries = putEntry[K, V](entries, key, value, eq));
    }
}

def removeEntry[K, V](entries : List[Entry[K, V]], key : K, eq : K -> K -> Bool) : List[Entry[K, V]] {
    match entries {
        case Nil => return Nil();
        case Cons { head, tail } => {
            if (eq(entryKey[K, V](head))(key)) {
                return tail;
            }
            return Cons(head = head, tail = removeEntry[K, V](tail, key, eq));
        }
    }
}

export def remove[K, V](map : Map[K, V], key : K, eq : K -> K -> Bool) : Map[K, V] {
    match map {
        case Map { entries } => return Map(entries = removeEntry[K, V](entries, key, eq));
    }
}

export def size[K, V](map : Map[K, V]) : Int {
    match map {
        case Map { entries } => return list.length[Entry[K, V]](entries);
    }
}

export def entries[K, V](map : Map[K, V]) : List[Entry[K, V]] {
    match map {
        case Map { entries } => return entries;
    }
}

export def keys[K, V](map : Map[K, V]) : List[K] {
    match map {
        case Map { entries } => return list.map[Entry[K, V], K](entries, entryKey[K, V]);
    }
}

export def values[K, V](map : Map[K, V]) : List[V] {
    match map {
        case Map { entries } => return list.map[Entry[K, V], V](entries, entryValue[K, V]);
    }
}

export def fromList[K, V](entries : List[Entry[K, V]], eq : K -> K -> Bool) : Map[K, V] {
    match entries {
        case Nil => return empty[K, V]();
        case Cons { head, tail } => {
            return put[K, V](fromList[K, V](tail, eq), entryKey[K, V](head), entryValue[K, V](head), eq);
        }
    }
}
