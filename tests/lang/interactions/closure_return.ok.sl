//@ pair: closure return
fun make_greeter(move prefix: String) -> fun(str) -> String {
    return fun[move prefix](who: str) -> String {
        return f"{prefix}{who}";
    };
}
fun main() {
    const g = make_greeter(String("hello "));
    assert(g("slang") == "hello slang");
}
