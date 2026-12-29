"""Write the f32 results of expected.json from the accuracy rules of WGSL.

This script needs mpmath, and the tests do not. A result with more than one
permitted word is a list of the smallest, the expected and the largest f32.
Each function follows its row in the section Floating Point Accuracy of WGSL
(https://www.w3.org/TR/WGSL/#floating-point-accuracy). As in the conformance
suite of WebGPU, the ends of the arguments give the ends of a result. No
device supplies a value.
"""

import json
from itertools import product
from pathlib import Path

from mpmath import mp

EXPECTED = Path(__file__).with_name("expected.json")


def f32(x, rounding=mp.nint):
    # All values of the cases are zero or in the normal range.
    if not x:
        return x
    step = mp.ldexp(1, mp.frexp(x)[1] - 24)
    return rounding(x / step) * step


def ulp(x):
    # At a power of two, WGSL takes the smaller of the two distances.
    fraction, exponent = mp.frexp(abs(x))
    return mp.ldexp(1, exponent - 24 - (fraction == 0.5))


def span(*ranges):
    return min(low for low, _ in ranges), max(high for _, high in ranges)


def permitted(function, *args, error=None):
    """The range of the f32 results. An argument is a value or a range, and the function is monotone in it."""

    def ends(*xs):
        exact = function(*xs)
        if error is None:  # correctly rounded: up or down
            return f32(exact, mp.floor), f32(exact, mp.ceil)
        limit = error(exact, *xs)
        return f32(exact - limit, mp.ceil), f32(exact + limit, mp.floor)

    return span(*(ends(*xs) for xs in product(*(arg if isinstance(arg, tuple) else [mp.mpf(arg)] for arg in args))))


def add(x, y):
    return permitted(lambda a, b: a + b, x, y)


def sub(x, y):
    return permitted(lambda a, b: a - b, x, y)


def mul(x, y):
    return permitted(lambda a, b: a * b, x, y)


def div(x, y):
    return permitted(lambda a, b: a / b, x, y, error=lambda exact, *_: 2.5 * ulp(exact))


def inverse_sqrt(x):
    return permitted(lambda a: 1 / mp.sqrt(a), x, error=lambda exact, _: 2 * ulp(exact))


def sqrt(x):
    return div(1, inverse_sqrt(x))


def log(x, function=mp.log):
    return permitted(function, x, error=lambda exact, a: mp.mpf(2)**-21 if 0.5 <= a <= 2 else 3 * ulp(exact))


def exp(x, function=mp.exp):
    return permitted(function, x, error=lambda exact, a: (3 + 2 * abs(a)) * ulp(exact))


def atan2(y, x):
    return permitted(mp.atan2, y, x, error=lambda exact, *_: 4096 * ulp(exact))


def within(function, x, error):
    return permitted(function, x, error=lambda *_: mp.mpf(error))


def exact(value):
    return value, (value, value)


def constant(text):
    # WGSL leaves open which of its two neighbors a decimal constant becomes.
    return f32(mp.mpf(text), mp.floor), f32(mp.mpf(text), mp.ceil)


def literal(text):
    # Naga takes the nearest value for a constant of the programs, on each device.
    return f32(mp.mpf(text))


def functions(v, w, other, divisor):
    """The expected value and the range of each result in one lane of defined.functions, in the order of the program."""
    leg = sqrt(sub(1, mul(v, v)))
    yield mp.acos(v), span(atan2(leg, v), within(mp.acos, v, "6.77e-5"))
    yield mp.asin(v), span(atan2(v, leg), within(mp.asin, v, "6.81e-5"))
    yield mp.atan(w), atan2(w, 1)
    yield mp.atanh(v), mul(log(div(add(1, v), sub(1, v))), 0.5)
    yield mp.cos(w), within(mp.cos, w, 2**-11)
    yield mp.sin(w), within(mp.sin, w, 2**-11)
    yield mp.tan(v), div(within(mp.sin, v, 2**-11), within(mp.cos, v, 2**-11))
    yield mp.cosh(w), mul(add(exp(w), exp(-w)), 0.5)
    yield mp.sinh(w), mul(sub(exp(w), exp(-w)), 0.5)
    quotient = div(mul(sub(exp(v), exp(-v)), 0.5), mul(add(exp(v), exp(-v)), 0.5))
    yield mp.tanh(v), span(quotient, within(mp.tanh, v, "1e-5"))
    yield mp.asinh(w), log(add(w, sqrt(add(mul(w, w), 1))))
    yield mp.acosh(w), log(add(w, sqrt(sub(mul(w, w), 1))))
    yield mp.atan2(-v, w), atan2(-v, w)
    yield mp.exp(v), exp(v)
    yield 2**w, exp(w, lambda x: 2**x)
    yield mp.log(w), log(w)
    log2 = log(w, lambda x: mp.log(x, 2))
    yield mp.log(w, 2), log2
    yield w**v, exp(mul(v, log2), lambda x: 2**x)
    yield mp.sqrt(w), sqrt(w)
    yield 1 / mp.sqrt(w), inverse_sqrt(w)
    yield mp.degrees(v), mul(v, constant("57.295779513082322865"))
    yield mp.radians(w * 50), mul(mul(w, 50), constant("0.017453292519943295474"))
    for factor in (mp.mpf(0.25), other):
        yield v * (1 - factor) + w * factor, add(mul(v, sub(1, factor)), mul(w, factor))
    low, high = literal("0.1"), literal("0.9")
    t = (v - low) / (high - low)
    # Each factor has the same t.
    yield t * t * (3 - 2 * t), span(*(mul(mul(x, x), sub(3, mul(2, x))) for x in div(sub(v, low), sub(high, low))))
    yield v * w + v, add(mul(v, w), v)
    quotient = mp.floor(w / divisor)
    yield divisor * quotient - w, sub(mul(divisor, quotient), w)
    yield exact(mp.ceil(w) - w)
    yield exact(max(0, w - literal("1.6")))
    yield exact(min(w, literal("1.6")))
    yield exact(-mp.floor(w))
    yield exact(mp.mpf(v > 0.5))
    smaller, larger = min(v, literal("0.6")), max(v, literal("0.4"))
    yield smaller + larger, add(smaller, larger)
    scaled = v * 8 if v < 0.5 else v / 2
    yield scaled + w, add(scaled, w)
    whole = mp.floor(w)
    yield (whole - w) / 2 - whole, sub((whole - w) / 2, whole)
    fraction, exponent = mp.frexp(w * 8)
    yield fraction + exponent, add(fraction, exponent)
    y = literal("2.1")
    yield exact(y - 2 if v < 0.5 else y / 4)


def vectors():
    """The same for defined.vectors. The dot products of its integers are exact."""
    yield mp.sqrt(26), sqrt(26)
    yield mp.sqrt(25), sqrt(25)
    yield exact(-7)
    yield mp.sqrt(4), sqrt(4)
    yield from map(exact, (-11, 13, -5))
    yield 2 / mp.sqrt(14), div(2, sqrt(14))
    x, y = literal("0.6"), literal("-0.8")
    yield from map(exact, (x, -y, x / 2))
    k = sub(1, mul(0.25, sub(1, mul(y, y))))
    yield -mp.sqrt(1 - (1 - y * y) / 4), sub(y / 2, add(y / 2, sqrt(k)))
    yield from map(exact, (0, 0, 1, 2, -2, -3, 7.5, -10, -1, -2, 2, 3))


def row_norms():
    """The norm of each row of row_norms.measure, with the gain 2."""
    for square in (25, 100, 169):
        yield 2 * mp.sqrt(square), mul(sqrt(square), 2)


def shortest(x):
    """The shortest decimal of an f32."""
    return next(value for digits in range(1, 10) if f32(mp.mpf(value := float(f"{float(x):.{digits}g}"))) == x)


def word(expected, ends):
    low, high = ends
    assert low <= f32(expected) <= high
    return shortest(low) if low == high else [shortest(x) for x in (low, f32(expected), high)]


def results():
    with mp.workprec(96):  # four times the precision of f32
        lanes = ("0.3", "1.3", "0.7", "0.4"), ("0.7", "2.1", "0.3", "0.9")
        pairs = zip(*(functions(*map(literal, lane)) for lane in lanes), strict=True)
        yield "defined.functions", "0", [word(*result) for pair in pairs for result in pair]
        yield "defined.vectors", "0", [word(*result) for result in vectors()]
        rows = [value for i, result in enumerate(row_norms()) for value in (i, word(*result))]
        yield "row_norms.measure", "1", [*rows, 0, 0]


def write(text):
    """The text of expected.json with the calculated results."""
    for case, buffer, values in results():
        start = text.index('"after"', text.index(f'"{case}"'))
        start = text.index("[", text.index(f'"{buffer}"', start))
        _, end = json.JSONDecoder().raw_decode(text, start)
        text = text[:start] + "[\n        " + ",\n        ".join(map(json.dumps, values)) + "\n      ]" + text[end:]
    return text


if __name__ == "__main__":
    EXPECTED.write_text(write(EXPECTED.read_text()))
