import std.collections;
import std.sync;

pub enum JobKind {
    Empty,
    Square(i64),
    Add(i64, i64),
}

pub struct Job {
    pub id: i64;
    pub kind: JobKind;
}

pub struct Metrics {
    pub completed: i64;
    pub checksum: i64;
    pub cleanups: i64;
}

pub fun eval_job(job: *Job) -> i64 {
    return match job.kind {
        JobKind.Empty => 0,
        JobKind.Square(x) => x * x,
        JobKind.Add(a, b) => a + b,
    };
}

pub fun make_batch() -> collections.Deque![Job] {
    var q = collections.Deque![Job]();
    q.push_back(Job.{ id: 1, kind: JobKind.Square(4) });
    q.push_back(Job.{ id: 2, kind: JobKind.Add(10, 5) });
    q.push_back(Job.{ id: 3, kind: JobKind.Square(6) });
    q.push_back(Job.{ id: 4, kind: JobKind.Add(20, 3) });
    return q;
}

pub fun record(m: *sync.Mutex![Metrics], value: i64) {
    var g = m.lock();
    g.completed += 1;
    g.checksum += value;
}

pub fun record_cleanup(m: *sync.Mutex![Metrics]) {
    var g = m.lock();
    g.cleanups += 1;
}
