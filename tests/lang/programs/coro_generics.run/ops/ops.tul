import std.collections;
import stream;

pub fun double_all(xs: []i64) -> collections.Vec![i64] {
    const c1 = Chan![i64](cap: 4);
    const c2 = Chan![i64](cap: 4);
    const c3 = Chan![i64](cap: 4);
    const t1 = cor stream.relay![i64](c1, c2);
    const t2 = cor stream.map_channel![i64, i64](c2, c3, fun(n: i64) -> i64 { return n * 2; });
    for x <- xs { c1 <- x; }
    c1.close();
    var out = collections.Vec![i64]();
    for v <- c3 {
        out.push(v);
    }
    assert(wait t1 == (xs.len() as i64));
    assert(wait t2 == (xs.len() as i64));
    return out;
}

pub fun tag_all(xs: []str, prefix: str) -> collections.Vec![String] {
    const c1 = Chan![String](cap: 4);
    const c2 = Chan![String](cap: 4);
    const p = String(prefix);
    const t = cor stream.map_channel![String, String](
        c1,
        c2,
        fun[move p](s: String) -> String { return f"{p}{s}"; },
    );
    for x <- xs { c1 <- String(x); }
    c1.close();
    var out = collections.Vec![String]();
    for v <- c2 {
        out.push(move v);
    }
    assert(wait t == (xs.len() as i64));
    return out;
}
