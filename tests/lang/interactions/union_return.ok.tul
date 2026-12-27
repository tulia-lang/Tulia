//@ pair: union return
fun parse_flag(ok: bool) -> Union![i64, String] {
    if ok { return 77; }
    return String("err");
}
fun main() {
    const a = parse_flag(true);
    const b = parse_flag(false);
    var sum: i64 = 0;
    if const n: i64 = a { sum += n; }
    if const s: String = b { sum += s.len() as i64; }
    assert(sum == 80);
}
