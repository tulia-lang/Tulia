//@ pair: union task
fun measure(move u: Union![i64, String]) -> i64 {
    return match u {
        n: i64 => n,
        s: String => s.len() as i64,
    };
}
fun main() {
    const u1: Union![i64, String] = String("union");
    const u2: Union![i64, String] = 11;
    const t1 = cor measure(move u1);
    const t2 = cor measure(move u2);
    assert(wait t1 + wait t2 == 16);
}
