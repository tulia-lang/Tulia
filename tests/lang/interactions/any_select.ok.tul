//@ pair: any select
fun main() {
    const ch = Chan![i64](cap: 1);
    const a: Any = 21;
    ch <- 1;
    var out: i64 = 0;
    select {
        const tag <- ch {
            if const n: i64 = a { out = n + tag; }
        }
    }
    assert(out == 22);
}
