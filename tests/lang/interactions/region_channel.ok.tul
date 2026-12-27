//@ pair: region channel
import std.collections;
fun main() {
    const ch = Chan![String](cap: 1);
    const summary = region r {
        var v = collections.Vec![String]@(region: r)();
        v.push(String@(region: r)("reg"));
        yield String(v[0][..]);
    };
    ch <- move summary;
    assert(<- ch == "reg");
}
