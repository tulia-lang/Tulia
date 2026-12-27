//@ kind: program
import std.collections;
import std.core;
import contracts;
import shapes;
import renderer;

fun main() {
    const r = shapes.Rect.{ w: 3, h: 4 };
    const s = shapes.Square.{ side: 5 };
    println(renderer.render_generic(r.&));
    println(renderer.render_generic(s.&));

    var scene = collections.Vec![core.Owned![contracts.Drawable]]();
    scene.push(core.Owned(shapes.Rect.{ w: 2, h: 6 }) as core.Owned![contracts.Drawable]);
    scene.push(core.Owned(shapes.Square.{ side: 7 }) as core.Owned![contracts.Drawable]);
    const labels = renderer.render_owned(scene[..]);
    for line <- labels[..] {
        println(f"dyn:{line}");
    }
}
