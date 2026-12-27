//@ pair: region select
import std.collections;
fun main() {
    const ch = Chan![i64](cap: 1);
    ch <- 5;
    var out: i64 = 0;
    select {
        const n <- ch {
            out = region r {
                var v = collections.Vec![i64]@(region: r)();
                v.push(n);
                v.push(n * 2);
                yield v[0] + v[1];
            };
        }
    }
    assert(out == 15);
}
