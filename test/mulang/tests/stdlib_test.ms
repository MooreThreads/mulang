# Ported from test/test_mulang.ml: test_stdlib_hash_runtime and list tests.
import std.json as json;
import std.test as test;
import std.hash as hash;
import std.list as list;
import std.map as map;
from std.list import List, Nil, Cons;

def hashes(u : Unit) : Unit {
    test.check(test.int,"hash_int",569,hash.hash_int(42));
    test.check(test.int,"hash_bool true",528,hash.hash_bool(true));
    test.check(test.int,"hash_bool false",527,hash.hash_bool(false));
    test.check(test.int,"hash_string",602801,hash.hash_string("abc"));
    test.check(test.int,"combine",619169,hash.combine(hash.hash_int(1),hash.hash_string("abc")));
}
def construction(u : Unit) : Unit {
    val xs : List[Int] = Cons(1,Cons(2,Nil()));
    test.check(test.list(test.int),"list construction",list.range(1,3),xs);
    test.check(test.int,"length",2,list.length(xs));
}
def higher_order(u : Unit) : Unit {
    val xs = list.range(0,5);
    test.check(test.list(test.int),"map",list.range(1,6),list.map(xs,$x : Int => x+1));
    test.check(test.list(test.int),"reverse",Cons(4,Cons(3,Cons(2,Cons(1,Cons(0,Nil()))))),list.reverse(xs));
    test.check(test.int,"fold",10,list.fold(xs,0,$sum : Int => $x : Int => sum+x));
    test.check_true("all",list.all(xs,$x : Int => x<5));
    test.check_false("any",list.any(xs,$x : Int => x>5));
}
def maps(u : Unit) : Unit {
    val empty = map.empty[Int,String]();
    val entries = map.put(empty,1,"one",$a : Int => $b : Int => a==b);
    test.check_true("map contains",map.contains(entries,1,$a : Int => $b : Int => a==b));
    test.check_false("map misses",map.contains(entries,2,$a : Int => $b : Int => a==b));
}
def json_document(u : Unit) : Unit {
    val text = "{\"schema\":\"demo\",\"count\":3,\"ratio\":2.5,\"ok\":true,\"gap\":null,\"tags\":[\"a\",\"b\"],\"nested\":{\"deep\":\"value\"}}";
    val doc = json.parse(text,"demo.json");
    test.check_true("json parse handle",doc != 0);
    test.check(test.string,"json object kind","object",json.kind(doc));
    test.check(test.string,"json field text","demo",json.text(json.get(doc,"schema")));
    test.check(test.int,"json field integer",3,json.integer(json.get(doc,"count")));
    test.check_true("json field float",json.floating(json.get(doc,"ratio")) == 2.5);
    test.check(test.string,"json float kind","float",json.kind(json.get(doc,"ratio")));
    test.check_true("json field bool",json.boolean(json.get(doc,"ok")));
    test.check_true("json null field",json.is_null(json.get(doc,"gap")));
    test.check(test.int,"json missing key",0,json.get(doc,"absent"));
    val tags = json.get(doc,"tags");
    test.check(test.int,"json array size",2,json.size(tags));
    test.check(test.string,"json array item","b",json.text(json.at(tags,1)));
    test.check(test.int,"json array out of range",0,json.at(tags,5));
    val nested = json.get(doc,"nested");
    test.check(test.string,"json nested field","value",json.text(json.get(nested,"deep")));
    json.release(doc);
}
def json_edges(u : Unit) : Unit {
    val doc = json.parse("{\"esc\":\"a\\nb\\u00e9\\ud83d\\ude00\",\"neg\":-7,\"big\":12345678901}","edges.json");
    test.check_true("json escapes parse",doc != 0);
    test.check(test.string,"json escaped text","a\nbé😀",json.text(json.get(doc,"esc")));
    test.check(test.int,"json negative integer",-7,json.integer(json.get(doc,"neg")));
    test.check(test.int,"json large integer",12345678901,json.integer(json.get(doc,"big")));
    json.release(doc);
    val bad = json.parse("{\"broken\":","bad.json");
    test.check_true("json syntax error handle",bad == 0);
    test.check_true("json syntax error text",json.error() != "");
}
test.run("stdlib",[
    test.group("ported",[
        test.test_case("hash runtime",hashes),test.test_case("list construction",construction),
        test.test_case("list higher order",higher_order),test.test_case("map runtime",maps)
    ]),
    test.group("json",[
        test.test_case("json document",json_document),
        test.test_case("json edges",json_edges)
    ])
]);
