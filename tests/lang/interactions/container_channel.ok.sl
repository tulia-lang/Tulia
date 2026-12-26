//@ pair: container channel
import std.collections;
fun main() {
    // Also exercises capacity-3 channel ring-buffer wrap-around with owned containers.
    const ch = Chan![collections.Vec![String]](cap: 3);
    ch <- collections.Vec.from([String("first")]);
    ch <- collections.Vec.from([String("second")]);
    ch <- collections.Vec.from([String("third")]);
    const a = <- ch;
    assert(a[0] == "first");
    ch <- collections.Vec.from([String("fourth")]);
    const b = <- ch;
    const c = <- ch;
    const d = <- ch;
    assert(b[0] == "second" and c[0] == "third" and d[0] == "fourth");
    // Verify wrapped-around unread items are dropped cleanly when the channel drops.
    const ch2 = Chan![String](cap: 3);
    ch2 <- String("x1");
    ch2 <- String("x2");
    ch2 <- String("x3");
    _ = <- ch2;
    ch2 <- String("x4");
}
