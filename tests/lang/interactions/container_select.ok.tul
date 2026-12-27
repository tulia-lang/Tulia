//@ pair: container select
import std.collections;
fun main() {
    const ch = Chan![collections.Vec![String]](cap: 1);
    select { ch <- collections.Vec.from([String("sel")]) {} }
    var got_len: usize = 0;
    select { const v <- ch { got_len = v.len(); } }
    assert(got_len == 1);
}
