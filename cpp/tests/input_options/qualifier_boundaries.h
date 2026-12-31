// A namespace is removed from `n::X`, not from the end of another name:
// `In::Q` and `other::n::Y` hold `n::` too.
#pragma once

namespace other { namespace n { struct Y { int y; }; } }

namespace n {

struct X { int x; };

struct In {
    enum Q { Q1 = 9, Q2 };
    struct T { int t; };
    Q q;
    T t;
};

template <typename V>
struct Outer {
    struct Bin { enum Q { Q3 = 1, Q4 }; Q q; };
    Bin bin;
};

In::T make();
In::Q kind(const In::T& t, const n::X& x);
::n::X own(const ::n::In::T* t);
n::In::T own_nested();
other::n::Y foreign();

}
