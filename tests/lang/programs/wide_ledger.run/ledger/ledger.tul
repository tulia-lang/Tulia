import std.collections;
import math;

pub struct Account {
    pub name: String;
    pub entries: collections.Vec![math.EntryBits];
}

pub fun balance(acct: *Account) -> bigint {
    var sum: bigint = 0;
    for e <- acct.entries[..] {
        sum += e.amount as bigint;
    }
    return sum;
}
