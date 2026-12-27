//@ pair: any task
fun run_with_any(n: i64) -> i64 {
    const v: i64 = n + 3;
    const a: Any = v;
    return match a {
        x: i64 => x * 2,
        _ => 0,
    };
}
fun main() {
    const t = cor run_with_any(4);
    assert(wait t == 14);
}
