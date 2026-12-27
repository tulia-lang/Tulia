import std.collections;
import std.process;

pub struct StepResult {
    pub label: String;
    pub ok: bool;
    pub text: String;
}

fun bytes_to_string(raw: []u8) -> String {
    var out = String("");
    for b <- raw {
        out.push_char(b as char);
    }
    return out;
}

pub fun run_step(label: str, cmd: []str) -> StepResult {
    return match process.run(cmd) {
        Result.Ok(out) => StepResult.{
            label: String(label),
            ok: out.status.is_success(),
            text: bytes_to_string(out.stdout[..]),
        },
        Result.Err(_) => StepResult.{
            label: String(label),
            ok: false,
            text: String(""),
        },
    };
}

pub fun run_all(move steps: collections.Vec![(str, collections.Vec![str])]) -> collections.Vec![StepResult] {
    var results = collections.Vec![StepResult]();
    for step <- move steps {
        const (label, cmd) = move step;
        results.push(run_step(label, cmd[..]));
    }
    return results;
}
