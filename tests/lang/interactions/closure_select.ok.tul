//@ pair: closure select
fun main() {
    const ch = Chan![i64](cap: 1);
    const base: i64 = 10;
    const produce = fun[base](c: Chan![i64]) { c <- base + 5; };
    const t = cor produce(ch);
    var res: i64 = 0;
    select { const v <- ch { res = v; } }
    wait t;
    assert(res == 15);
}
