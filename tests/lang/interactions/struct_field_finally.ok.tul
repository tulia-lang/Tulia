//@ pair: struct_field finally
struct State { msg: String; closed: bool; }
fun main() {
    var st = State.{ msg: String("run"), closed: false };
    for i <- 0..4 {
        st.msg.extend(".");
        if i == 2 { break; }
    } finally {
        st.msg.extend("done");
        st.closed = true;
    }
    assert(st.closed and st.msg == "run...done");
}
