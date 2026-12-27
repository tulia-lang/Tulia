//@ pair: region return
import std.collections;
fun build_from_region() -> String {
    return region r {
        var v = collections.Vec![String]@(region: r)();
        v.push(String@(region: r)("hi"));
        v.push(String@(region: r)("!"));
        yield f"{v[0]}{v[1]}";
    };
}
fun main() {
    assert(build_from_region() == "hi!");
}
