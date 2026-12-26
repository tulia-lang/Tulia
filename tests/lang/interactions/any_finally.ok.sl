//@ pair: any finally
fun main() {
    const a: Any = 7;
    var out: i64 = 0;
    for i <- 0..3 {
        if i == 1 { break; }
    } finally {
        if const n: i64 = a { out = n; }
    }
    assert(out == 7);
}
