//@ pair: local select
fun main() {
    const ch = Chan![String](cap: 1);
    const s = String("sel-local");
    select { ch <- move s {} }
    var out = String("");
    select { const v <- ch { out = move v; } }
    assert(out == "sel-local");
}
