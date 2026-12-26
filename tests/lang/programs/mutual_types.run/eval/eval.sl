import model;

fun check_nonzero(n: i64) -> Result![i64, String] {
    if n == 0 { return Result.Err(String("zero")); }
    return Result.Ok(n);
}

pub fun eval_expr(e: *model.Expr) -> Result![i64, String] {
    return match e.* {
        model.Expr.Lit(v) => Result.Ok(v.raw),
        model.Expr.Add(a, b) => {
            const x = eval_expr(a.*.&)?;
            const y = eval_expr(b.*.&)?;
            yield Result.Ok(x + y);
        }
        model.Expr.Mul(a, b) => {
            const x = eval_expr(a.*.&)?;
            const y = eval_expr(b.*.&)?;
            yield Result.Ok(x * y);
        }
        model.Expr.Neg(x) => {
            const v = eval_expr(x.*.&)?;
            _ = check_nonzero(v)?;
            yield Result.Ok(-v);
        }
    };
}
