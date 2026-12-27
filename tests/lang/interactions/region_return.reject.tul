//@ pair: region return
fun escape() -> *i64 {
    region r {
        var x = 1;
        return x.&; //~ S0041
    }
}
fun main() { _ = escape(); }
