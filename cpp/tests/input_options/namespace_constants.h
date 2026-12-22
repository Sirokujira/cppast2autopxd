// Namespace-scope and file-scope variables: a constant keeps its `const`,
// no initializer reaches the pxd, and what only LOOKS like an initializer
// (enum values, operator names, default arguments) is left alone.
#pragma once

const int FILE_CONST = 1;
int with_default(int a = 3);

namespace settings {

const bool FLAG = true;
const unsigned int BITS = 1u << 3;
constexpr double RATIO = 3.14;
constexpr int computed = int(4);
static const char* const NAME = "x = y";
const char* greeting = "hi";
const int TABLE[2] = {1, 2};
const unsigned int BRACED{4};
extern const int EXTERNAL;
extern int counter;

enum Level { LOW = 1, HIGH = 2 };

struct Item {
    int size = 5;
    static constexpr int LIMIT = 9;
    constexpr int doubled() const { return 2 * size; }
    bool operator==(const Item& other) const;
};

int by_value(const int amount);
constexpr int twice(int v) { return 2 * v; }

}  // namespace settings
