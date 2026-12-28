#pragma once
// Syntax cython does not know, around declarations it does (#67, #68).
#include <array>
#include <functional>
#include <memory>

enum { BEFORE };
typedef enum { LOW = -1, /* a, comment */ HIGH = (1 << 2) } Level;
enum { UNRELATED = 1 };

namespace mod {

class Shape {
public:
    virtual ~Shape() = default;
    virtual int run(int by) = 0;
private:
    static int hidden;
};

class Impl final : public Shape {
public:
    Impl() noexcept {}
    Impl(const Impl&) = delete;
    int run(int by) override { return by + 1; }
    int quiet() const noexcept(true) { return 3; }
    int vol() volatile { return 4; }
    bool operator!() const { return true; }
    explicit operator bool() const { return false; }
    operator int() const { return 0; }
};

struct Record {
    mutable int cached;
    unsigned flag : 3;
    struct { int x; } pos;
    Record() : cached(0), flag(1) {}
private:
    int secret;
};

template <class T = int, class A = std::allocator<T>>
class Defaulted { public: T value; };
template <> class Defaulted<float> { public: int specialized; };
template <class T> using Boxed = Defaulted<T>;

template <class... Ts> int count(Ts...) { return int(sizeof...(Ts)); }
std::array<int, 3> triple();
void on_event(std::function<void(int)> handler);
int (*callback())(int);

inline int padded(int a, int b = 3, const char* s = "a, b(") {
    return s[0] == 'a' ? (b == 3 ? 105 : a + b + 3) : 5;
}

}  // namespace mod
