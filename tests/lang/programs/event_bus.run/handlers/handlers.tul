pub fun make_scorer(bonus: Any) -> fun(Union![i64, String]) -> i64 {
    const extra: i64 = match bonus {
        n: i64 => n,
        _ => 0,
    };
    return fun[extra](ev: Union![i64, String]) -> i64 {
        return match ev {
            n: i64 => n + extra,
            s: String => (s.len() as i64) + extra,
        };
    };
}
