//@ pair: local destructor
import std.sync;
struct Track {
    log: *sync.Mutex![i64];
    tag: i64;
    fun drop(self: *mut Self) {
        var g = self.log.lock();
        g.* = g.* * 10 + self.tag;
    }
}
fun main() {
    const log = sync.Mutex(0);
    {
        const a = Track.{ log: log.&, tag: 1 };
        const b = Track.{ log: log.&, tag: 2 };
        _ = a.tag + b.tag;
    }
    assert(log.lock().* == 21);
}
