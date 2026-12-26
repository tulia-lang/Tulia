//@ pair: container task
import std.collections;
fun extend_and_count(move xs: collections.Vec![String]) -> usize {
    var v = move xs;
    v.push(String("c"));
    return v.len();
}
fun main() {
    const v = collections.Vec.from([String("a"), String("b")]);
    const t = cor extend_and_count(move v);
    assert(wait t == 3);
}
