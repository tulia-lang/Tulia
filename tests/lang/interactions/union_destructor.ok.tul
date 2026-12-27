//@ pair: union destructor
import std.sync;
struct Tracked {
    drops: *sync.Atomic![i64];
    fun drop(self: *mut Self) { _ = self.drops.fetch_add(1); }
}
fun main() {
    const drops = sync.Atomic![i64]();
    {
        var u: Union![i64, Tracked] = Tracked.{ drops: drops.& };
        u = 5;
        assert(drops.load() == 1);
        u = Tracked.{ drops: drops.& };
    }
    assert(drops.load() == 2);
}
