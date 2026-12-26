//@ pair: closure finally
fun main() {
    var cleaned: i64 = 0;
    const mark = fun[cleaned.&mut]() { cleaned.* += 1; };
    for i <- 0..5 {
        if i == 2 { break; }
    } finally {
        mark();
    }
    assert(cleaned == 1);
}
