import contracts;

pub struct Rect {
    pub w: i64;
    pub h: i64;
}

pub struct Square {
    pub side: i64;
}

fits contracts.Drawable for Rect {
    fun describe(self: *Self) -> String {
        return f"rect({self.w}x{self.h})";
    }
}

fits contracts.Measurable for Rect {
    fun area(self: *Self) -> i64 {
        return self.w * self.h;
    }
}

fits contracts.Drawable for Square {
    fun describe(self: *Self) -> String {
        return f"square({self.side})";
    }
}

fits contracts.Measurable for Square {
    fun area(self: *Self) -> i64 {
        return self.side * self.side;
    }
}
