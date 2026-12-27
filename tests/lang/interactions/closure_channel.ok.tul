//@ pair: closure channel
fun main() {
    const ch = Chan![String](cap: 2);
    const tag = String("cc:");
    const sender = fun[ch, move tag](n: i64) {
        ch <- f"{tag}{n}";
    };
    const t = cor sender(7);
    const got = <- ch;
    wait t;
    assert(got == "cc:7");
}
