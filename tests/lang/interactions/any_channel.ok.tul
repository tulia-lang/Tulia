//@ pair: any channel
fun main() {
    const ch = Chan![i64](cap: 1);
    const a: Any = 99;
    if const n: i64 = a { ch <- n; }
    assert(<- ch == 99);
}
