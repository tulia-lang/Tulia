//@ pair: any loop
import std.collections;
fun main() {
    var items = collections.Vec![Any]();
    items.push(10 as Any);
    items.push("abc" as Any);
    items.push(5 as Any);
    var total: i64 = 0;
    for item <- items[..] {
        match item {
            n: i64 => { total += n; }
            s: str => { total += s.len() as i64; }
            _ => {}
        }
    }
    assert(total == 18);
}
