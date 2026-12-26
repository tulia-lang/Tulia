//@ pair: container return
import std.collections;
fun build_map() -> collections.HashMap![String, collections.Vec![i64]] {
    var m = collections.HashMap![String, collections.Vec![i64]]();
    _ = m.insert(String("nums"), collections.Vec.from([10, 20, 30]));
    return m;
}
fun main() {
    const m = build_map();
    assert(m["nums"].len() == 3 and m["nums"][2] == 30);
}
