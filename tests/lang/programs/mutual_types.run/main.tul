//@ kind: program
import std.core;
import model;
import eval;

fun main() {
    const e = model.mul(
        model.add(model.lit(2), model.lit(3)),
        model.Expr.Neg(core.Owned(model.lit(4))),
    );
    println(model.format_expr(e.&));
    match eval.eval_expr(e.&) {
        Result.Ok(v) => { println(f"val={v}"); }
        Result.Err(msg) => { println(f"err={msg}"); }
    }
    const zero_neg = model.Expr.Neg(core.Owned(model.lit(0)));
    match eval.eval_expr(zero_neg.&) {
        Result.Ok(v) => { println(f"val={v}"); }
        Result.Err(msg) => { println(f"err={msg}"); }
    }
}
