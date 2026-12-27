//@ pair: local task
fun take_len(move s: String) -> usize { return s.len(); }
fun main() {
    const s = String("hello-task");
    const t = cor take_len(move s);
    assert(wait t == 10);
}
