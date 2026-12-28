#pragma once
// Names that are ordinary C++ and reserved in Cython (#63). Inline, so that
// tests/test_reserved_names_and_bases.py can compile and call them.
namespace demo {

struct Pod {
    int pass = 3;
    float in[3] = {1.0f, 2.0f, 3.0f};
    int (*async)(int in) = nullptr;
    struct Inner { int is = 13; int (*plain)(int) = nullptr; };
};

class Reader {
public:
    int lambda = 7;
    void import(int n = 1) { lambda += n; }
    static int global() { return 11; }
    template <typename T> T with(T from) { return from; }
    enum Kind { None = 9, Some };
};

inline int raise(int x) { return x + 1; }
static int yield = 5;

enum Token { IF = 4, pass, WORD };

// cython ignores a quoted name inside an enum class: skipped
enum class Mode { None, On = 2 };

// a type cannot be renamed at every use: skipped, and so is `held`
struct is { int v; };
struct Holder { is* held; int kept = 6; };

}  // namespace demo
