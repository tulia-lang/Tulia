//@ rule: coroutine.cancel
import std.time;

/// Counted loops near integer bounds must clamp their per-turn budget without wrapping.
fun count_up_i64(start: i64, limit: i64) -> i64 {
    var i = start;
    var count: i64 = 0;
    for i < limit {
        count += 1;
        i += 1;
    }
    return count;
}

fun count_up_u64(start: u64, limit: u64) -> u64 {
    var i = start;
    var count: u64 = 0;
    for i < limit {
        count += 1;
        i += 1;
    }
    return count;
}

fun count_down_i64(start: i64, limit: i64) -> i64 {
    var i = start;
    var count: i64 = 0;
    for i > limit {
        count += 1;
        i -= 1;
    }
    return count;
}

fun count_down_u64(start: u64, limit: u64) -> u64 {
    var i = start;
    var count: u64 = 0;
    for i > limit {
        count += 1;
        i -= 1;
    }
    return count;
}

fun show_i64(res: Result![i64, Task![i64]]) {
    match move res {
        Result.Ok(v) => println(f"{v}"),
        Result.Err(t) => {
            t.cancel();
            println("timeout");
        }
    }
}

fun show_u64(res: Result![u64, Task![u64]]) {
    match move res {
        Result.Ok(v) => println(f"{v}"),
        Result.Err(t) => {
            t.cancel();
            println("timeout");
        }
    }
}

fun main() {
    const t1 = cor count_up_i64(i64.max() - 7, i64.max());
    show_i64(t1.wait_timeout(time.seconds(2)));

    const t2 = cor count_up_u64(u64.max() - 9, u64.max());
    show_u64(t2.wait_timeout(time.seconds(2)));

    const t3 = cor count_down_i64(i64.min() + 6, i64.min());
    show_i64(t3.wait_timeout(time.seconds(2)));

    const t4 = cor count_down_u64(5, 0);
    show_u64(t4.wait_timeout(time.seconds(2)));
}
