//@ pair: local finally
fun main() {
    var s = String("init");
    var ran: i64 = 0;
    for i <- 0..5 {
        s.extend("a");
        if i == 1 { break; }
    } finally {
        s.extend("!");
        ran += 1;
    }
    assert(ran == 1);
    assert(s == "initaa!");
}
