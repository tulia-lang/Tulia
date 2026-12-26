import std.collections;

pub struct Record {
    pub name: String;
    pub score: i64;
    pub active: bool;
}

pub struct Envelope![T] {
    pub kind: String;
    pub items: collections.Vec![T];
}

pub fun total_score(records: []Record) -> i64 {
    var sum: i64 = 0;
    for r <- records {
        sum += r.score;
    }
    return sum;
}
