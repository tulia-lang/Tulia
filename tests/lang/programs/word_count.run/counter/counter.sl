import std.collections;
import tokenizer;

pub struct Summary {
    pub lines: i64;
    pub words: i64;
    pub bytes: i64;
    pub counts: collections.HashMap![String, i64];
}

fun worker(in_ch: Chan![String], out_ch: Chan![tokenizer.ChunkStats]) {
    for line <- in_ch {
        out_ch <- tokenizer.count_line(line[..]);
    }
}

pub fun count_concurrent(text: str, workers: i64) -> Summary {
    const lines = tokenizer.split_lines(text);
    const in_ch = Chan![String](cap: 8);
    const out_ch = Chan![tokenizer.ChunkStats](cap: 8);
    var tasks = collections.Vec![Task![()]]();
    for _ <- 0..workers {
        tasks.push(cor worker(in_ch, out_ch));
    }
    const n = lines.len();
    for line <- move lines {
        in_ch <- move line;
    }
    in_ch.close();

    var sum = Summary.{
        lines: 0,
        words: 0,
        bytes: 0,
        counts: collections.HashMap![String, i64](),
    };
    for _ <- 0..n {
        const part = <- out_ch;
        sum.lines += part.lines;
        sum.words += part.words;
        sum.bytes += part.bytes;
        for k, v <- part.counts {
            const prev = match sum.counts.get(k[..]) {
                Option.Some(old) => old.*,
                Option.None => 0,
            };
            _ = sum.counts.insert(String(k[..]), prev + v);
        }
    }
    _ = Task.all(move tasks);
    return sum;
}
