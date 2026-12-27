//@ pair: local loop
fun main() {
    var acc = String("");
    for i <- 0..5 {
        if i == 2 { continue; }
        acc.extend(f"{i}" as str);
        if i == 3 { break; }
    }
    assert(acc == "013");
}
