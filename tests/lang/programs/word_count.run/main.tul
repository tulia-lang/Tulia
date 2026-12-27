//@ stdin: input.txt
//@ kind: program timing
import std.collections;
import std.io;
import counter;

fun read_all_stdin() -> String {
    var inp = io.stdin();
    var out = String("");
    var buf = [0 as u8; 64];
    for {
        match inp.read(buf[..]) {
            Result.Ok(n) => {
                if n == 0 { break; }
                for i <- 0..n { out.push_char(buf[i] as char); }
            }
            Result.Err(_) => { break; }
        }
    }
    return out;
}

fun main() {
    const text = read_all_stdin();
    const sum = counter.count_concurrent(text[..], 2);
    println(f"lines={sum.lines} words={sum.words} bytes={sum.bytes}");
    var keys = collections.Vec![String]();
    for k, _ <- sum.counts { keys.push(String(k[..])); }
    collections.sort(keys[..]);
    for k <- keys[..] {
        println(f"{k}:{sum.counts[k[..]]}");
    }
}
