//@ kind: program
import std.json;
import schema;
import transform;

fun main() {
    const raw = "[{\"name\":\"ada\",\"score\":95,\"active\":true},{\"name\":\"linus\",\"score\":40,\"active\":false},{\"name\":\"grace\",\"score\":88,\"active\":true}]";
    const min_score: i64 = 50;
    const pred = fun[min_score](r: *schema.Record) -> bool {
        return r.active and r.score >= min_score;
    };
    match transform.parse_and_filter(raw, pred) {
        Result.Ok(env) => {
            const sum = schema.total_score(env.items[..]);
            println(f"count={env.items.len()} sum={sum}");
            println(json.encode(env.&).unwrap_or(String("err")));
        }
        Result.Err(msg) => {
            println(f"err:{msg}");
        }
    }
}
