//@ pair: region task
import std.collections;
fun use_reg(r: *mut Region) {
    var v = collections.Vec![i64]@(region: r)();
    v.push(1);
}
fun main() {
    region r {
        const t = cor use_reg(r); //~ S0043
        wait t;
    }
}
