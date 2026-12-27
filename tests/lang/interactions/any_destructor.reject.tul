//@ pair: any destructor
import std.sync;
struct OwnedDrop {
    drops: *sync.Atomic![i64];
    fun drop(self: *mut Self) { _ = self.drops.fetch_add(1); }
}
fun main() {
    const drops = sync.Atomic![i64]();
    const a: Any = OwnedDrop.{ drops: drops.& }; //~ S0025
    _ = a;
}
