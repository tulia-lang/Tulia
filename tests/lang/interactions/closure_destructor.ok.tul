//@ pair: closure destructor
import std.sync;
struct Guard {
    drops: *sync.Atomic![i64];
    fun drop(self: *mut Self) { _ = self.drops.fetch_add(1); }
}
fun main() {
    const drops = sync.Atomic![i64]();
    {
        const g = Guard.{ drops: drops.& };
        const f = fun[move g]() -> i64 { return g.drops.load(); };
        assert(f() == 0);
    }
    assert(drops.load() == 1);
}
