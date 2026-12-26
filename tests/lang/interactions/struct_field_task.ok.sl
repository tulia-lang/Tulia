//@ pair: struct_field task
struct Item { label: String; weight: i64; }
fun score(move it: Item) -> i64 { return (it.label.len() as i64) + it.weight; }
fun main() {
    const it = Item.{ label: String("box"), weight: 7 };
    const t = cor score(move it);
    assert(wait t == 10);
}
