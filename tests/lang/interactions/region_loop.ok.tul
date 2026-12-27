//@ pair: region loop
import std.collections;
fun main() {
    var total: i64 = 0;
    for i <- 0..6 {
        const n = region r {
            var v = collections.Vec![i64]@(region: r)();
            for j <- 0..4 { v.push(i + j); }
            yield v[3];
        };
        if i == 2 { continue; }
        total += n;
        if i == 4 { break; }
    }
    assert(total == 3 + 4 + 6 + 7);
}
