//@ pair: union loop
fun main() {
    var u: Union![i64, String] = 0;
    for i <- 0..4 {
        if i % 2 == 0 { u = f"n{i}"; } else { const v: i64 = i * 10; u = v; }
    }
    const last = match u { n: i64 => n, s: String => s.len() as i64 };
    assert(last == 30);
}
