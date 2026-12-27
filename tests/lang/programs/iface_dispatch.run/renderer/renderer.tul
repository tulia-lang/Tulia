import std.collections;
import std.core;
import contracts;

pub fun render_generic![T: contracts.Drawable + contracts.Measurable](item: *T) -> String {
    return f"{item.describe()} area={item.area()}";
}

pub fun render_owned(items: []core.Owned![contracts.Drawable]) -> collections.Vec![String] {
    var out = collections.Vec![String]();
    for item <- items {
        out.push(item.describe());
    }
    return out;
}
