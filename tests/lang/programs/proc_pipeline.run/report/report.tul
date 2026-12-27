import std.collections;
import runner;

fun trim_newline(s: str) -> String {
    var out = String("");
    for _, ch <- s {
        if ch != '\n' and ch != '\r' {
            out.push_char(ch);
        }
    }
    return out;
}

pub fun summarize(results: []runner.StepResult, fmt_line: fun(str, bool, str) -> String) -> collections.Vec![String] {
    var lines = collections.Vec![String]();
    for r <- results {
        const clean = trim_newline(r.text[..]);
        lines.push(fmt_line(r.label[..], r.ok, clean[..]));
    }
    return lines;
}
