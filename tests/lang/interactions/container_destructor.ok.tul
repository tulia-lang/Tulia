//@ pair: container destructor
import std.collections;
import std.sync;
struct Token {
    drops: *sync.Atomic![i64];
    fun drop(self: *mut Self) { _ = self.drops.fetch_add(1); }
}
fun main() {
    const drops = sync.Atomic![i64]();
    {
        var v = collections.Vec![Token]();
        v.push(Token.{ drops: drops.& });
        v.push(Token.{ drops: drops.& });
        var q = collections.Deque![Token]();
        q.push_back(Token.{ drops: drops.& });
        var m = collections.HashMap![String, Token]();
        _ = m.insert(String("k"), Token.{ drops: drops.& });
    }
    assert(drops.load() == 4);
}
