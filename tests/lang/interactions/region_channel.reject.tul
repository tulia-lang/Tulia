//@ pair: region channel
fun main() {
    const ch = Chan![*mut Region](cap: 1);
    region r {
        ch <- r; //~ S0043
    }
}
