//@ pair: struct_field channel
import std.collections;
struct Packet { tag: String; nums: collections.Vec![i64]; }
fun main() {
    const ch = Chan![Packet](cap: 1);
    var p = Packet.{ tag: String("pk"), nums: collections.Vec.from([1, 2, 3]) };
    ch <- move p;
    const got = <- ch;
    assert(got.tag == "pk" and got.nums.len() == 3);
}
