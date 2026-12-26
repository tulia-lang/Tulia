//@ kind: program timing
import ops;

fun main() {
    const nums = [1, 3, 5, 7];
    const doubled = ops.double_all(nums[..]);
    for n <- doubled[..] { print(f"{n} "); }
    println("");
    const tags = ["a", "b", "c"];
    const labeled = ops.tag_all(tags[..], "k:");
    for s <- labeled[..] { println(s); }
}
