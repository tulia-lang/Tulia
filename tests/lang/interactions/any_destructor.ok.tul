//@ pair: any destructor
import std.sync;
struct Holder {
    drops: *sync.Atomic![i64];
    tag: Any;
    fun drop(self: *mut Self) {
        if const n: i64 = self.tag { _ = self.drops.fetch_add(n); }
    }
}
fun main() {
    const drops = sync.Atomic![i64]();
    {
        const h = Holder.{ drops: drops.&, tag: 3 as Any };
        _ = h;
    }
    assert(drops.load() == 3);
}
