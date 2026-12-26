//@ pair: union channel
fun main() {
    const ch = Chan![Union![i64, String]](cap: 2);
    ch <- (4 as Union![i64, String]);
    ch <- (String("abc") as Union![i64, String]);
    const a = <- ch;
    const b = <- ch;
    const sa = match a { n: i64 => n, s: String => s.len() as i64 };
    const sb = match b { n: i64 => n, s: String => s.len() as i64 };
    assert(sa == 4 and sb == 3);
}
