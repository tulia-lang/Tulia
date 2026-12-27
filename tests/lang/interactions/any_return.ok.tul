//@ pair: any return
fun wrap(flag: bool) -> Any {
    if flag { return "yes" as Any; }
    return 12 as Any;
}
fun main() {
    const a = wrap(true);
    const b = wrap(false);
    var score: i64 = 0;
    if const s: str = a { score += s.len() as i64; }
    if const n: i64 = b { score += n; }
    assert(score == 15);
}
