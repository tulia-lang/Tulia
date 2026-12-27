import std.sync;
import jobs;

pub fun run_worker(
    work_ch: Chan![jobs.Job],
    cancel_ch: Chan![i64],
    done_ch: Chan![i64],
    metrics: sync.Arc![sync.Mutex![jobs.Metrics]],
) {
    var ran: i64 = 0;
    for {
        var stop = false;
        select {
            const job, ok <- work_ch {
                if not ok {
                    stop = true;
                } else {
                    const v = jobs.eval_job(job.&);
                    jobs.record(metrics.*.&, v);
                    ran += 1;
                    done_ch <- job.id;
                }
            }
            const _ <- cancel_ch {
                stop = true;
            }
        }
        if stop { break; }
    } finally {
        jobs.record_cleanup(metrics.*.&);
    }
    _ = ran;
}
