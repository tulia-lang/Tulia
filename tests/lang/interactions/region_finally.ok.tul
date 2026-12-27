//@ pair: region finally
fun main() {
    var fin_len: usize = 0;
    for i <- 0..3 {
        const got = region r {
            var s = String@(region: r)("step");
            s.extend(f"-{i}" as str);
            yield s.len();
        };
        fin_len += got;
        if i == 1 { break; }
    } finally {
        fin_len += 100;
    }
    assert(fin_len == 112);
}
