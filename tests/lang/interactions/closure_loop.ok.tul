//@ pair: closure loop
fun main() {
    var sum: i64 = 0;
    const add = fun[sum.&mut](x: i64) { sum.* += x; };
    for i <- 1..5 { add(i); }
    assert(sum == 10);
}
