//@ pair: union finally
fun main() {
    var u: Union![i64, String] = 1;
    for i <- 0..3 {
        if i == 1 { break; }
    } finally {
        u = String("done");
    }
    var ok = false;
    if const s: String = u { ok = (s == "done"); }
    assert(ok);
}
