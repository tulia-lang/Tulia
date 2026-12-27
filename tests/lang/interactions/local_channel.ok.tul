//@ pair: local channel
fun main() {
    const ch = Chan![String](cap: 2);
    const s = String("local-chan");
    ch <- move s;
    const got = <- ch;
    assert(got == "local-chan");
}
