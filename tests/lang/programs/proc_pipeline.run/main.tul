//@ kind: program
import std.collections;
import runner;
import report;

fun main() {
    var steps = collections.Vec![(str, collections.Vec![str])]();
    steps.push(("greet", collections.Vec.from(["echo", "hello-proc"])));
    steps.push(("check", collections.Vec.from(["true"])));
    steps.push(("math", collections.Vec.from(["sh", "-c", "printf '%d' $((6 * 7))"])));
    const results = runner.run_all(move steps);
    const tag = String("STEP");
    const lines = report.summarize(
        results[..],
        fun[move tag](label: str, ok: bool, txt: str) -> String {
            return f"{tag} {label} ok={ok} out={txt}";
        },
    );
    for line <- lines[..] {
        println(line);
    }
}
