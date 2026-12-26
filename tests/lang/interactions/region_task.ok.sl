//@ pair: region task
import std.collections;
fun summarize_in_task() -> i64 {
    return region r {
        var v = collections.Vec![i64]@(region: r)();
        v.push(10);
        v.push(20);
        yield v[0] + v[1];
    };
}
fun main() {
    const t = cor summarize_in_task();
    assert(wait t == 30);
}
