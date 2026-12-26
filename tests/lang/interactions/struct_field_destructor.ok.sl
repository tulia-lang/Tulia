//@ pair: struct_field destructor
import std.sync;
struct Part {
    drops: *sync.Atomic![i64];
    fun drop(self: *mut Self) { _ = self.drops.fetch_add(1); }
}
struct Pair { a: Part; b: Part; }
enum TwoOwned { Both(Part, Part), Empty }
fun main() {
    const drops = sync.Atomic![i64]();
    {
        const p = Pair.{ a: Part.{ drops: drops.& }, b: Part.{ drops: drops.& } };
        const e = TwoOwned.Both(Part.{ drops: drops.& }, Part.{ drops: drops.& });
        _ = p;
        _ = e;
    }
    assert(drops.load() == 4);
}
