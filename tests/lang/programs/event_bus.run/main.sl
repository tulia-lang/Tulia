//@ kind: program timing
import std.sync;
import bus;
import handlers;

fun main() {
    const events = Chan![Union![i64, String]](cap: 4);
    const stop_ch = Chan![i64](cap: 1);
    const ack_ch = Chan![i64](cap: 4);
    const stats = sync.Arc(sync.Mutex(bus.BusStats.{
        handled: 0,
        score: 0,
        guards_dropped: 0,
    }));
    const scorer = handlers.make_scorer(10 as Any);
    const t = cor bus.dispatch_loop(events, stop_ch, ack_ch, scorer, stats.dup());

    events <- (5 as Union![i64, String]);
    const a1 = <- ack_ch;
    events <- (String("hello") as Union![i64, String]);
    const a2 = <- ack_ch;
    events <- (20 as Union![i64, String]);
    const a3 = <- ack_ch;

    stop_ch <- 1;
    wait t;
    const g = stats.lock();
    println(f"acks={a1},{a2},{a3} handled={g.handled} score={g.score} guards={g.guards_dropped}");
}
