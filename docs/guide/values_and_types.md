# Values and types

Somebody keeps a weather diary. Every evening they write down how warm it was, whether it rained, and a few words about the day. Each of these notes is a **value**, and each value has a **type**: a number, a yes or no, a piece of text.

The type says what can be done with a value. Temperatures can be added, words cannot. The compiler knows the type of everything in a program before it runs, so that a number never ends up where a text belongs. In this chapter we fill the diary and meet the types that every program uses.

## At a glance

- `const` names a value that never changes, and `var` one that can.
- Whole numbers are `i64`, numbers with a fraction `f64`, yes or no is `bool`, and text is `str` or `String`.
- Types never convert by themselves. `as` converts, and `checked_as` does so only if nothing is lost.
- Several values together are a tuple, `(A, B)`, or an array, `[3]T`. A slice, `[]T`, is a view of a part of an array.

## Names for values: `const` and `var`

```tulia run
fun main() {
    const warmest = 31;  // never changes
    var rainy_days = 0;  // can change
    rainy_days = 1;
    rainy_days += 1;     // short for: rainy_days = rainy_days + 1
    println(f"{warmest} degrees, {rainy_days} days with rain");
}
```

```text output
31 degrees, 2 days with rain
```

Take `const` whenever you can. Whoever reads the program then knows that the value stays what it is, and the compiler makes sure of it:

```tulia reject=S0005
fun main() {
    const warmest = 31;
    warmest += 1; // S0005: a `const` does not change
}
```

This holds for all of the value. If it consists of parts, such as the elements of a list, these cannot change either.

### Writing the type

In the examples above, the compiler found the types by itself: `31` is a whole number, so `warmest` is an `i64`. You can also write the type, after a colon. That is useful when you want another one than the usual, or when there is no value yet:

```tulia run
fun main() {
    const humidity: u8 = 80; // a small number, from 0 to 255
    var rain: f64;           // no value given: starts at zero
    rain += 2.5;
    println(f"{humidity} % humidity, {rain} mm of rain");
}
```

```text output
80 % humidity, 2.5 mm of rain
```

A `var` without a value starts as the **zero value** of its type: `0`, `false`, or empty text. Nothing in Tulia ever starts with whatever happened to be in memory. A few types have no zero value, and there the compiler asks you for one ([`S0020`](../errors/S0020.md)).

> [!NOTE]
> This book writes such names in small letters with `_` between words, as in `rainy_days`, types as `RainGauge`, and constants outside of functions as `MAX_DAYS`. That is a habit which makes programs easy to read, not a rule of the language. Names may use the letters of any language, so `const größe = 2;` and `const 计数器 = 0;` are fine. The compiler warns about a name that mixes Cyrillic letters with Latin ones, since `pаy` with a Cyrillic `а` looks just like `pay`.

## Whole numbers: `i64`, `u8`, `usize`

The type of `31` is `i64` when nothing says otherwise. The `i` stands for *integer*, a whole number with or without a minus sign, and 64 is the number of bits that it takes in memory. A `u` in front, for *unsigned*, means that there are no negative numbers.

| Type | Numbers | For |
| --- | --- | --- |
| `i64` | about 9 quintillion in both directions | nearly everything |
| `u8` | 0 to 255 | bytes |
| `usize` | 0 to the largest address | lengths and positions |
| `i1` to `i512`, `u1` to `u512` | depends on the bits | file formats, cryptography, saving memory |
| `bigint` | no limit | numbers that outgrow all others |

```tulia run
fun main() {
    println(f"{7 / 2} {7 % 2} {2 ** 10}"); // division, its remainder, and a power
    println(f"{1_000_000} {0xFF} {0b1010}"); // `_` for the eye, hexadecimal, binary
    println(f"{i8.min()} to {i8.max()}");    // every such type knows its limits
}
```

```text output
3 1 1024
1000000 255 10
-128 to 127
```

Dividing whole numbers gives a whole number: `7 / 2` is 3, and the fraction is gone. If you want it, use the numbers of the [next section](values_and_types.md#numbers-with-a-fraction-f64).

### When a result does not fit: `RT0016`

The counter in an old car has room for six digits. After kilometre 999,999 it shows 0 again, and nobody can tell that from a new car. The same can happen to a number that has a fixed amount of bits. In Tulia this is a mistake, and the program stops:

```tulia trap=RT0016
fun main() {
    var visitors: u8 = 255; // the largest `u8`
    visitors += 1;          // RT0016: 256 does not fit
    println(visitors);
}
```

`tulia run`, `tulia test` and builds without `-O` check this at every step. Fast builds leave the check out, and the number starts again at the other end, as in the car.

Sometimes starting again is what you want, and sometimes you want to know whether the result fits. For both there is a method, which does the same in every build:

```tulia run
fun main() {
    const visitors: u8 = 250;
    println(visitors.wrapping_add(10));                 // goes on at 0 after 255
    println(visitors.checked_add(10).unwrap_or(255));   // 255 if it does not fit
    const grains: bigint = 2;
    println(grains ** 100);                             // a `bigint` always fits
}
```

```text output
4
255
1267650600228229401496703205376
```

`checked_add` gives an `Option`, the type from the [first program](first_program.md#reading-an-argument-import-and-envarg) that holds a value or nothing.

## Numbers with a fraction: `f64`

A number with a point in it, such as `21.5`, is an `f64`, a *floating-point* number of 64 bits. `1.5e10` is another way to write 15 billion. There is also `f32`, which is half as large and less exact.

```tulia run
fun main() {
    const morning = 14.5;
    const evening = 20.0;
    const mean = (morning + evening) / 2.0;
    println(mean);
    println(f"{mean:.1f}");      // one digit after the point
    println(0.1 + 0.2 == 0.3);   // surprise!
    println(0.1 + 0.2);
}
```

```text output
17.25
17.2
false
0.30000000000000004
```

The last two lines are no mistake of Tulia. An `f64` has room for about 16 digits, and it stores them in binary, where 0.1 has no end, just as one third has none in decimal. The result is a tiny bit off, and `println` shows it: it writes as many digits as it takes to read back exactly the same number. For a text that people read, say how many digits you want, as with `:.1f` above. And do not ask whether two such numbers are equal. Ask whether they are close.

> [!TIP]
> Count money in cents, as an `i64`. Where fractions have to be exact, use a `bigrat`, which keeps one third as 1/3. A `bigfloat` has as many digits as you ask for.

## Yes or no: `bool`

A `bool` is `true` or `false`. Comparing two values gives one: `==` asks whether they are equal, `!=` whether they differ, and `<`, `<=`, `>` and `>=` which one is larger. `and`, `or` and `not` combine them:

```tulia run
fun main() {
    const degrees = 24;
    const rain = false;
    const warm = degrees > 20;
    println(f"warm: {warm}, swim: {warm and not rain}, umbrella: {rain or degrees < 5}");
}
```

```text output
warm: true, swim: true, umbrella: false
```

Only a `bool` is a yes or no. The number 0 does not count as `false`, and an empty text neither.

## From one type to another: `as`

Both sides of an operator have the same type. A whole number and one with a fraction cannot simply be added, because the program should say which kind of result it wants:

```tulia reject=S0028
fun main() {
    const days = 3;
    const rain = 7.5;
    println(rain / days); // S0028: an `f64` and an `i64`
}
```

`as` converts a number to another type. It never fails, but something may be lost: a float loses its fraction, and a narrower integer the bits that have no room. `checked_as` notices the loss, and gives an `Option`:

```tulia run
fun main() {
    const days = 3;
    const rain = 7.5;
    println(rain / days as f64);                      // 3 becomes 3.0
    println(3.99 as i64);                             // the fraction is cut off
    println(300 as u8);                               // 300 - 256: rarely what you want
    println(300.checked_as![u8]().unwrap_or(255));    // notices that 300 does not fit
    println(i64.from_str("42").unwrap_or(0) + 1);     // text to number
}
```

```text output
2.5
3
44
255
43
```

The last line turns text into a number. That can fail, since anything may stand in a text. What `from_str` gives in that case, and how to look at it, is told in the chapter on [errors](errors.md).

## Text: `str`, `String` and `char`

There are two types for text. A `str` only looks at text that is somewhere else, for example in the program itself, as every text between quotes is. A `String` has memory of its own, so it can grow:

```tulia run
fun main() {
    const place = "Nairobi";      // a `str`
    var note = String("dry");     // a `String`, with a copy of the text
    note.extend(", windy");
    note.push_char('!');          // a `char`, one character
    println(f"{place}: {note}");
}
```

```text output
Nairobi: dry, windy!
```

Why two? Looking at text costs nothing, while a `String` has to ask for memory. Most functions only want to look, so they take a `str`, and a `String` can be lent to them as `note[..]`. The chapter on [ownership](ownership.md) has the whole story.

### Showing values: `{x:.2f}`

In a format string, a colon after the value says how to show it:

```tulia run
fun main() {
    const degrees = 21.456;
    println(f"[{degrees:.1f}] [{degrees:8.2f}] [{42:05}] [{255:x}]");
    println(f"[{"rain":>8}] [{"rain":<8}] [{"rain":^8}]");
    println(f"{{braces}} are written twice");
}
```

```text output
[21.5] [   21.46] [00042] [ff]
[    rain] [rain    ] [  rain  ]
{braces} are written twice
```

`.1f` stands for one digit after the point, and `8` for a width of eight characters. `05` fills up with zeros, `x` is hexadecimal, and `<`, `>` and `^` put the value to the left, to the right or in the middle. The [reference](../reference/lexical.md) lists all of them.

### Text is made of bytes

Computers store text as bytes, numbers from 0 to 255. Tulia uses the encoding UTF-8, in which a letter like `Z` takes one byte and others take two to four. Lengths and positions count bytes, because then they are known without reading the text:

```tulia run
fun main() {
    const name = "Zoë";
    println(f"{name.len()} bytes, the first is {name[0]}"); // 90 stands for Z
    for i, c <- name { println(f"{i}: {c}"); }              // each character, and where it starts
    println(name[..2]);                                     // the first two bytes
}
```

```text output
4 bytes, the first is 90
0: Z
1: o
2: ë
Zo
```

The line with `for` is a loop, which does something with each character. The chapter on [control flow](control_flow.md) introduces it.

> [!WARNING]
> `name[..3]` would cut the `ë` in two, and the program stops with [`RT0020`](../errors/RT0020.md). Use the positions that a loop gives you, not ones that you counted by eye. Bytes from a file or from the network become text with `str.from_utf8(bytes)`, which checks them first.

## A few values together: tuples

A day in the diary has a place, a temperature, and rain or not. A **tuple** keeps a few values together, whatever their types are:

```tulia run
fun main() {
    const today = ("Nairobi", 24.5, false);  // its type is (str, f64, bool)
    println(f"{today.0}: {today.1} degrees"); // the parts have numbers, from 0
    const (place, _, rain) = today;           // or give them names; `_` leaves one out
    println(f"rain in {place}: {rain}");
}
```

```text output
Nairobi: 24.5 degrees
rain in Nairobi: false
```

Tuples are handy for two or three values that stay together for a moment. When you catch yourself counting parts, it is time for a [struct](structs_and_enums.md#several-values-with-names-struct), where every part has a name.

## Many values of one type: arrays and slices

An **array** holds a fixed number of values of the same type, side by side in memory. Its length is part of the type: `[5]i64` is an array of five `i64`.

```tulia run
fun main() {
    var week = [18, 21, 24, 23, 19];           // a [5]i64
    week[0] = 17;                              // positions start at 0
    println(f"{week.len()} days, first {week[0]}, last {week[4]}");

    const middle = week[1..4];                 // a slice of days 1, 2 and 3
    println(f"{middle} are {middle.len()} days");

    const empty = [0; 7];                      // seven zeros
    println(f"{empty}");
}
```

```text output
5 days, first 17, last 19
[21, 24, 23] are 3 days
[0, 0, 0, 0, 0, 0, 0]
```

`week[1..4]` is a **slice**, a view of a part of the array. Its type is `[]i64`, without a length, and nothing is copied: a slice only knows where its first element is and how many there are. The end of a range is not included, so `1..4` stands for 1, 2 and 3, and `week[..]` for all of them.

![The array week holds five numbers side by side. The slice week[1..4] leads to the second of them and has the length 3.](../images/slice.svg)

Functions that work on many values take a slice, so that they do not care how many there are. An `f"{...}"` can show arrays and slices as they are.

A position that does not exist stops the program. In some languages, the program would go on with whatever lies in memory behind the array:

```tulia trap=RT0010
fun main() {
    const week = [18, 21, 24, 23, 19];
    println(week[5]); // RT0010: the last position is 4
}
```

An array never grows. For a list that does, there is `Vec`, which comes with the [collections](collections.md).

## Everyday text and number methods

`str` (and `String`, which lends its text) has Unicode-aware methods for searching, trimming, splitting, replacing, and changing case. Methods that inspect text return borrowed `str` slices without allocating; methods that build new text (`replace`, `to_lower`, `to_upper`, `to_ascii_lower`, `to_ascii_upper`) return a `String` in the active region.

```tulia run
fun main() {
    const line = "  alpha, beta; gamma  ";
    println(line.trim());
    println(line.contains("beta"));
    for part <- line.trim().split(", ", "; ") {
        println(part);
    }
    println("Straße".to_upper());
    println("Hello".to_ascii_lower());
}
```

```text output
alpha, beta; gamma
true
alpha
beta
gamma
STRASSE
hello
```

`==` between texts tells upper from lower case. To compare without it, say so on both sides. `as_ascii_caseless()` looks past the case of `A` to `Z`, which is what protocols such as HTTP want, and `as_caseless()` past that of every script. Neither copies the text, and the result also has an order and can be the key of a map.

```tulia run
fun main() {
    const header = "Content-Type";
    println(header == "content-type");
    println(header.as_ascii_caseless() == "content-type".as_ascii_caseless());
    println("Straße".as_caseless() == "STRASSE".as_caseless());
}
```

```text output
false
true
true
```

Fixed-width integers have `abs()` (signed only; traps `RT0016` on `T.min()`), `min(y)`, `max(y)`, `clamp(lo, hi)`, `checked_pow(exp)`, `saturating_add(y)`, and `saturating_sub(y)`. `f32` and `f64` have `is_nan`, `is_infinite`, `is_finite`, `abs`, `floor`, `ceil`, `round`, `trunc`, `sqrt`, `min`, `max`, `clamp`, `copysign`, `mul_add`, `to_bits`/`from_bits`, and transcendental methods (`sin`, `cos`, `exp`, `ln`, `log2`, `log10`, `hypot`, `cbrt`, and more); `std/math` provides `PI`, `TAU`, `E`, `SQRT_2`, `INFINITY`, `NEG_INFINITY`, and `NAN`.

```tulia run
import "std/math";

fun main() {
    println((-7).abs());
    println((250 as u8).saturating_add(20));
    println((2).checked_pow(10).expect("fits"));
    println((9.0).sqrt());
    println((math.FRAC_PI_2).sin());
}
```

```text output
7
255
1024
3
1
```

## What to use

| You have | Use |
| --- | --- |
| a whole number | `i64`; a length or position is a `usize` |
| a number with a fraction | `f64`; for money an `i64` of cents |
| a number of any size | `bigint` |
| yes or no | `bool` |
| text to look at | `str` |
| text that grows, or that you keep | `String` |
| two or three values for a moment | a tuple, `(A, B)` |
| a fixed number of values of one type | an array, `[3]T` |
| a part of an array, or a list of any length to look at | a slice, `[]T` |

## Going on

- Giving a name to a piece of a program: [Functions](functions.md).
- The exact rules: [Bindings and types](../reference/types_and_structs.md) and [how text and numbers are written](../reference/lexical.md).
