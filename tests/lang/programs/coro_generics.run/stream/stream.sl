fun forward_one![T](src: Chan![T], dst: Chan![T]) -> bool {
    var forwarded = false;
    select {
        const val, ok <- src {
            if ok {
                dst <- move val;
                forwarded = true;
            }
        }
    }
    return forwarded;
}

pub fun relay![T](src: Chan![T], dst: Chan![T]) -> i64 {
    var count: i64 = 0;
    for {
        if not forward_one(src, dst) { break; }
        count += 1;
    }
    dst.close();
    return count;
}

pub fun map_channel![A, B](src: Chan![A], dst: Chan![B], f: fun(A) -> B) -> i64 {
    var count: i64 = 0;
    for item <- src {
        dst <- f(move item);
        count += 1;
    }
    dst.close();
    return count;
}
