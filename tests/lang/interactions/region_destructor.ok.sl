//@ pair: region destructor
import std.collections;
import std.sync;
struct RDrop {
    drops: *sync.Atomic![i64];
    fun drop(self: *mut Self) { _ = self.drops.fetch_add(1); }
}
fun main() {
    const drops = sync.Atomic![i64]();
    region r {
        var v = collections.Vec![RDrop]@(region: r)();
        v.push(RDrop.{ drops: drops.& });
        v.push(RDrop.{ drops: drops.& });
        v.push(RDrop.{ drops: drops.& });
    }
    assert(drops.load() == 3);
}
