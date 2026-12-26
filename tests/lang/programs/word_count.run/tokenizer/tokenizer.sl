import std.collections;

pub struct ChunkStats {
    pub lines: i64;
    pub words: i64;
    pub bytes: i64;
    pub counts: collections.HashMap![String, i64];
}

fun is_sep(b: u8) -> bool {
    return b == 32 or b == 10 or b == 13 or b == 9;
}

pub fun split_lines(text: str) -> collections.Vec![String] {
    var out = collections.Vec![String]();
    var cur = String("");
    for _, ch <- text {
        if ch == '\n' {
            if cur.len() > 0 {
                out.push(move cur);
                cur = String("");
            }
        } else {
            cur.push_char(ch);
        }
    }
    if cur.len() > 0 {
        out.push(move cur);
    }
    return out;
}

pub fun count_line(line: str) -> ChunkStats {
    var counts = collections.HashMap![String, i64]();
    var words: i64 = 0;
    var cur = String("");
    const raw = line as []u8;
    for i <- 0..raw.len() {
        const b = raw[i];
        if is_sep(b) {
            if cur.len() > 0 {
                words += 1;
                const prev = match counts.get(cur[..]) {
                    Option.Some(v) => v.*,
                    Option.None => 0,
                };
                _ = counts.insert(move cur, prev + 1);
                cur = String("");
            }
        } else {
            cur.push_char(b as char);
        }
    }
    if cur.len() > 0 {
        words += 1;
        const prev = match counts.get(cur[..]) {
            Option.Some(v) => v.*,
            Option.None => 0,
        };
        _ = counts.insert(move cur, prev + 1);
    }
    return ChunkStats.{
        lines: 1,
        words: words,
        bytes: line.len() as i64,
        counts: move counts,
    };
}
