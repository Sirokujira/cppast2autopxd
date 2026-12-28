#pragma once
// Public bases (#64). A plain struct used as a base has to be a cppclass:
// cython crashes on `cdef cppclass Derived(SomeStruct)`.
namespace geo {

struct Point { float x = 1.5f; };
struct Label { int id = 2; };
struct Hidden { int secret = 0; };
struct Alone { int z; };

struct Named : public Point, public Label { int n = 3; };
class Leaf : public Named, private Hidden { public: int leaf() const { return 4; } };

template <typename T> struct Box { T value = T(5); };
struct IntBox : Box<int> { int extra = 6; };
template <typename T> struct Pair : Box<T> { T second = T(8); };

template <typename T, int N> struct Fixed { T first; };
struct Three : Fixed<float, 3> { int count = 7; };   // base not expressible

typedef Point Place;
struct Town : Place { int people = 9; };

}  // namespace geo
