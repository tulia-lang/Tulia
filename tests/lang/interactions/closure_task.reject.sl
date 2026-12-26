//@ pair: closure task
import std.core;
fun main() {
    const rc = core.Rc(1);
    const work = fun[move rc]() -> i64 { return rc.*; };
    const t = cor work(); //~ S0043
    _ = wait t;
}
