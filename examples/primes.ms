val limit : Int = 101;
var is_composite : Array[Bool] = new Array[Bool](limit, false);
var primes : Array[Int] = new Array[Int](limit, 0);
var prime_count : Int = 0;
var i : Int = 2;

while (i < limit) {
    if (not is_composite[i]) {
        primes[prime_count] = i;
        prime_count += 1;
        print(i);
    }

    var j : Int = 0;
    while (j < prime_count and i * primes[j] < limit) {
        is_composite[i * primes[j]] = true;
        if (i % primes[j] == 0) {
            break;
        }
        j += 1;
    }

    i += 1;
}
