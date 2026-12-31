// Records that have no name but their typedef's (#81): `struct X` would not
// compile. The others are here to stay as they are.
#pragma once

typedef struct { int a; double b; } Pair;
typedef enum { OFF, ON } Switch;
typedef union { int i; float f; } Word;
typedef struct Tagged { int c; } Tagged;
typedef struct tagged_s { int d; } Alias;
struct Plain { int e; Pair pair; };
typedef struct { Pair *first; Switch state; } Holder, *HolderPtr;

inline int sum(const Pair *p, Switch s, Word w, Tagged *t, Alias *u, Plain *x) {
    return p->a + s + w.i + t->c + u->d + x->e;
}
inline Pair *first(HolderPtr h) { return h->first; }

namespace app {
typedef struct { int width; } Size;
typedef enum { SMALL, LARGE } Scale;
inline int area(Size s, Scale k) { return s.width * (k + 1); }

class Shape {
public:
    typedef struct { int x; } Point;
    typedef enum { ROUND, FLAT } Kind;
    Point point;
    Kind kind;
};
}  // namespace app
