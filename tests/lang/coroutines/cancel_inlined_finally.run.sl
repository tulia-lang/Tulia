//@ rule: flow.finally
//@ matrix: workers=1,4
import std.sync;

fun waiter(m: *sync.Mutex![i64], started: Chan![i64], cleaned: *sync.Atomic![i64]) {
    var local_tag: i64 = 1;
    for {
        started <- local_tag;
        const g = m.lock();
        _ = g.*;
        break;
    } finally {
        _ = cleaned.fetch_add(local_tag);
    }
}

fun main() {
    const m = sync.Mutex(0);
    const started = Chan![i64](cap: 1);
    const cleaned = sync.Atomic![i64]();
    const hold = m.lock();
    const t = cor waiter(m.&, started, cleaned.&);
    _ = <- started;
    t.cancel();
    drop(move hold);
    println(f"cleaned={cleaned.load()}");
}
