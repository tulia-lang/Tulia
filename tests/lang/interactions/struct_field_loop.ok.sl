//@ pair: struct_field loop
struct Acc {
    text: String;
    count: i64;
    fun add(self: *mut Self, s: str) {
        self.text.extend(s);
        self.count += 1;
    }
}
fun main() {
    var a = Acc.{ text: String(""), count: 0 };
    for i <- 0..4 {
        if i == 1 { continue; }
        a.add(f"{i}" as str);
    }
    assert(a.count == 3 and a.text == "023");
}
