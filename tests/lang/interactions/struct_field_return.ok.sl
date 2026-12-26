//@ pair: struct_field return
import std.collections;
struct Bundle { name: String; items: collections.Vec![String]; }
fun make_bundle() -> Bundle {
    var v = collections.Vec![String]();
    v.push(String("one"));
    v.push(String("two"));
    return Bundle.{ name: String("b"), items: move v };
}
fun main() {
    const b = make_bundle();
    assert(b.name == "b" and b.items.len() == 2 and b.items[1] == "two");
}
