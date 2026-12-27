//@ pair: struct_field select
struct Msg { text: String; id: i64; }
fun main() {
    const ch = Chan![Msg](cap: 1);
    select { ch <- Msg.{ text: String("ok"), id: 9 } {} }
    var id: i64 = 0;
    var len: usize = 0;
    select {
        const m <- ch {
            id = m.id;
            len = m.text.len();
        }
    }
    assert(id == 9 and len == 2);
}
