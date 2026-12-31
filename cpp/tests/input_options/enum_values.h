// Values an enumerator may be printed with: a lone integer literal, and
// nothing for an expression. Shared with tests/test_generate.py.
#pragma once

const int BASE = 4;

enum Flat {
    SHIFT = 1 << 3,
    MINUS = 6 - 1,
    INVERTED = ~0,
    PARENS = (7),
    HEX = 0x1Fu,
    SUFFIX = 5UL,
    NEGATIVE = -2,
    SEPARATED = 1'000,
    LETTER = 'c',
    SIZE = sizeof(char[4]),
    NEGATED = -SHIFT,
    LAST = 3 /* comment */
};

template <typename T, int N>
class Detector {
public:
    enum Method { HARRIS = 1, NOBLE, SHIFTED = 1 << 4, BELOW = -3, FROM = BASE, PARAM = N, BYTES = sizeof(T) };
    enum class Scoped { A = 5, B };
    Method method;
};
