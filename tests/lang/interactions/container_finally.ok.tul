//@ pair: container finally
import std.collections;
fun main() {
    var v = collections.Vec![String]();
    for i <- 0..4 {
        v.push(f"item-{i}");
        if i == 1 { break; }
    } finally {
        v.push(String("final"));
    }
    assert(v.len() == 3 and v[2] == "final");
}
