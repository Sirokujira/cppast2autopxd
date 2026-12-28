#pragma once
// Types used before their definition (#69).
namespace fwd {

class Part;
struct Pod;
union Either;
template <class T> class Box;
enum class Mode : int;
class Unused;

class Owner {
public:
    Part* part = nullptr;
    Pod* pod = nullptr;
    Either* either = nullptr;
    Box<int>* box = nullptr;
    Mode mode = Mode(1);
};

class Part { public: int v = 1; Owner* owner = nullptr; };
class Unused { public: int u; };

typedef int grid_t[2][3];
struct Pod { int z = 2; grid_t grid; };
union Either { int i; float f; };
template <class T> class Box { public: T value = T(4); };
enum class Mode : int { Slow, Fast };

// The C idiom: the typedef comes first.
typedef struct list list_t;
struct list { list_t* next; int value; };
inline int first(list_t* l) { return l->value; }

}  // namespace fwd
