//@ kind: program
import std.collections;
import math;
import ledger;

fun main() {
    var acct = ledger.Account.{
        name: String("treasury"),
        entries: collections.Vec![math.EntryBits](),
    };
    acct.entries.push(math.EntryBits.{ code: 1, flags: 1, amount: 1500 });
    acct.entries.push(math.EntryBits.{ code: 2, flags: 0, amount: -250 });
    acct.entries.push(math.EntryBits.{ code: 3, flags: 1, amount: 750 });

    const bal = ledger.balance(acct.&);
    const amounts = [1500, 250, 750];
    const c1 = math.wide_checksum(amounts[..]);
    const c2 = math.wide_checksum(amounts[..]);
    assert(c1 == c2 and (c1 as bigint) > 0);

    const dot = math.simd_sum4([1, 2, 3, 4], [10, 20, 30, 40]);
    const share = math.exact_share(100, 3);
    assert(share * (3 as bigrat) == (100 as bigrat));
    println(f"{acct.name} bal={bal} dot={dot} share={share}");
}
