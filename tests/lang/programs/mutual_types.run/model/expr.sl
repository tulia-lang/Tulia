import std.core;

pub enum Expr {
    Lit(Val),
    Add(core.Owned![Expr], core.Owned![Expr]),
    Mul(core.Owned![Expr], core.Owned![Expr]),
    Neg(core.Owned![Expr]),
}

pub fun lit(n: i64) -> Expr {
    return Expr.Lit(make_int(n));
}

pub fun add(move a: Expr, move b: Expr) -> Expr {
    return Expr.Add(core.Owned(move a), core.Owned(move b));
}

pub fun mul(move a: Expr, move b: Expr) -> Expr {
    return Expr.Mul(core.Owned(move a), core.Owned(move b));
}
