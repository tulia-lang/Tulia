//@ pair: union select
fun main() {
    const ch = Chan![Union![i64, String]](cap: 1);
    select { ch <- (String("hello") as Union![i64, String]) {} }
    var n: i64 = 0;
    select {
        const u <- ch {
            n = match u { x: i64 => x, s: String => s.len() as i64 };
        }
    }
    assert(n == 5);
}
