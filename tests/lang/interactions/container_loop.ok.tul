//@ pair: container loop
import std.collections;
fun main() {
    var v = collections.Vec.from([String("a"), String("bb"), String("ccc")]);
    var q = collections.Deque.from([String("d"), String("ee")]);
    var total: usize = 0;
    for s <- v[..] { total += s.len(); }
    for s <- move q { total += s.len(); }
    var m = collections.HashMap![String, i64]();
    _ = m.insert(String("k"), 5);
    for _, val <- m { total += val as usize; }
    assert(total == 14);
}
