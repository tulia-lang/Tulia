pub struct Val {
    pub raw: i64;
    pub tag: str;
}

pub fun make_int(n: i64) -> Val {
    return Val.{ raw: n, tag: "int" };
}

pub fun format_expr(e: *Expr) -> String {
    return match e.* {
        Expr.Lit(v) => f"{v.raw}",
        Expr.Add(a, b) => f"({format_expr(a.*.&)}+{format_expr(b.*.&)})",
        Expr.Mul(a, b) => f"({format_expr(a.*.&)}*{format_expr(b.*.&)})",
        Expr.Neg(x) => f"(-{format_expr(x.*.&)})",
    };
}
