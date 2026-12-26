import std.collections;
import std.json;
import schema;

fun parse_one(v: *json.JsonValue) -> Result![schema.Record, String] {
    return match v.* {
        json.JsonValue.Object(obj) => {
            const name = match obj.get("name") {
                Option.Some(jv) => match jv.* {
                    json.JsonValue.Str(s) => String(s[..]),
                    _ => { return Result.Err(String("bad name")); }
                },
                Option.None => { return Result.Err(String("missing name")); }
            };
            const score = match obj.get("score") {
                Option.Some(jv) => match jv.* {
                    json.JsonValue.Int(n) => n,
                    _ => { return Result.Err(String("bad score")); }
                },
                Option.None => { return Result.Err(String("missing score")); }
            };
            const active = match obj.get("active") {
                Option.Some(jv) => match jv.* {
                    json.JsonValue.Bool(b) => b,
                    _ => { return Result.Err(String("bad active")); }
                },
                Option.None => false,
            };
            yield Result.Ok(schema.Record.{ name: move name, score: score, active: active });
        }
        _ => Result.Err(String("not an object")),
    };
}

pub fun parse_and_filter(
    raw: str,
    keep: fun(*schema.Record) -> bool,
) -> Result![schema.Envelope![schema.Record], String] {
    const doc = match json.parse(raw) {
        Result.Ok(d) => move d,
        Result.Err(_) => { return Result.Err(String("parse failed")); }
    };
    var kept = collections.Vec![schema.Record]();
    match doc {
        json.JsonValue.Array(arr) => {
            for item <- arr[..] {
                const rec = parse_one(item.&)?;
                if keep(rec.&) {
                    kept.push(move rec);
                }
            }
        }
        _ => { return Result.Err(String("expected array")); }
    }
    return Result.Ok(schema.Envelope![schema.Record].{
        kind: String("filtered"),
        items: move kept,
    });
}
