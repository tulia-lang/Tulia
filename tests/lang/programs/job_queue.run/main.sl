//@ kind: program timing
import std.sync;
import jobs;
import worker;

fun main() {
    var q = jobs.make_batch();
    const work_ch = Chan![jobs.Job](cap: 4);
    const cancel_ch = Chan![i64](cap: 2);
    const done_ch = Chan![i64](cap: 4);
    const metrics = sync.Arc(sync.Mutex(jobs.Metrics.{ completed: 0, checksum: 0, cleanups: 0 }));

    const w = cor worker.run_worker(work_ch, cancel_ch, done_ch, metrics.dup());
    for i <- 0..3 {
        if var Option.Some(job) = q.pop_front() {
            work_ch <- move job;
            _ = <- done_ch;
        }
        _ = i;
    }
    // Cancel before submitting the 4th job.
    cancel_ch <- 1;
    wait w;
    const g = metrics.lock();
    println(f"completed={g.completed} checksum={g.checksum} cleanups={g.cleanups} left={q.len()}");
}
