import std.sync;

pub struct BusStats {
    pub handled: i64;
    pub score: i64;
    pub guards_dropped: i64;
}

pub struct AuditGuard {
    stats: sync.Arc![sync.Mutex![BusStats]];
    pub fun new(stats: sync.Arc![sync.Mutex![BusStats]]) -> Self {
        return AuditGuard.{ stats: move stats };
    }
    pub fun drop(self: *mut Self) {
        var g = self.stats.lock();
        g.guards_dropped += 1;
    }
}

pub fun dispatch_loop(
    events: Chan![Union![i64, String]],
    stop_ch: Chan![i64],
    ack_ch: Chan![i64],
    handler: fun(Union![i64, String]) -> i64,
    stats: sync.Arc![sync.Mutex![BusStats]],
) {
    const guard = AuditGuard(stats.dup());
    for {
        var done = false;
        select {
            const ev <- events {
                const delta = handler(move ev);
                var g = stats.lock();
                g.handled += 1;
                g.score += delta;
                ack_ch <- delta;
            }
            const _ <- stop_ch {
                done = true;
            }
        }
        if done { break; }
    } finally {
        _ = guard;
    }
}
