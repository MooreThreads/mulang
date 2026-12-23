import std.random as random;
import std.test as test;
import test_support.compiler as compiler;

def sequences(u : Unit) : Unit {
    val stream = random.generator(42);
    val expected = [2027382,1226992407,551494037,961371815,1404753842];
    for (i in 0:expected.length()) {
        random.advance(stream, 1);
        test.check(test.int,"Park–Miller sequence",expected[i],stream.state);
    }
    val skipped = random.generator(42); random.advance(skipped, expected.length());
    test.check(test.int,"skip equals iteration",stream.state,skipped.state);
    random.advance(skipped, 0);
    test.check(test.int,"zero draws preserve state",stream.state,skipped.state);
    val large = random.generator(42);
    random.advance(large, 2147483646);
    test.check(test.int,"full period skip",42,large.state);
    test.check(test.int,"bounded next draw",2027382%7,random.below(large,7));
}
def permutations(u : Unit) : Unit {
    val stream = random.generator(42);
    test.check(test.array(test.int),"historical shuffle",[0,1,4,3,8,9,7,5,6,2],random.randperm(stream,10));
    test.check(test.int,"one draw per swap",90320905,stream.state);
    val empty = random.randperm(stream,0); val single = random.randperm(stream,1);
    test.check(test.int,"empty permutation",0,empty.length());
    test.check(test.array(test.int),"single permutation",[0],single);
    test.check(test.int,"trivial permutations consume no draws",90320905,stream.state);
    val words = ["zero","one","two","three","four","five","six","seven","eight","nine"];
    random.shuffle(random.generator(42),words);
    test.check(test.array(test.string),"generic in-place shuffle",["zero","one","four","three","eight","nine","seven","five","six","two"],words);
    val a = random.generator(42); val b = random.generator(42);
    for (epoch in 0:3) {
        test.check(test.array(test.int),"successive epochs reproduce",random.randperm(a,20),random.randperm(b,20));
    }
}
def rejected_inputs(u : Unit) : Unit {
    val bodies = ["random.generator(0);", "random.generator(2147483647);", "random.advance(random.generator(42),-1);", "random.below(random.generator(42),0);", "random.randperm(random.generator(42),-1);"];
    val messages = ["seed", "seed", "nonnegative", "positive", "nonnegative"];
    for (i in 0:bodies.length()) {
        val result = compiler.run_source("import std.random as random;\n"+bodies[i]);
        test.check_true("invalid random input rejected",result.status!=0);
        test.check_contains("invalid random input diagnostic",messages[i],result.stderr);
    }
}
test.run("random",[test.group("streams",[test.test_case("sequences and skip",sequences),test.test_case("permutations and shuffle",permutations),test.test_case("invalid inputs",rejected_inputs)])]);
