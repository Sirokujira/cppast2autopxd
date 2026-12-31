// `typename X::Y` inside templates, in the forms Cython can declare.
#pragma once
#include <vector>

namespace dep {

template <typename V> struct Vec {
    struct Item { V v; };
    typedef V value;
};

template <typename T>
class Outer {
public:
    struct In {
        enum Q { Q1 = 4, Q2 };
        struct Deep { T d; };
        typedef int Num;
        Q q;
        T n;
        Deep deep;
        typename In::Deep copy() const { return deep; }
    };
    typedef Vec<T> V;

    typename In::Q kind() const { return In::Q2; }
    typename In::Deep twice(const typename In::Deep& x) { return {x.d + x.d}; }
    typename Outer<T>::In::Q own_kind() const { return In::Q1; }
    typename dep::Outer<T>::In own() const { return {In::Q1, T(1), {T(2)}}; }
    typename In::Num count() const { return 3; }
    std::vector<typename In::Deep> list() const { return {{T(5)}}; }
    typename In::Deep field;
    typename Vec<T>::Item item() const { return {T(6)}; }
    typename Vec<T>::value value() const { return T(7); }
    typename Vec<T*>::Item pointer() const { return {nullptr}; }

    // cannot be written, or is not declared: skipped, never guessed
    typename V::Item through_typedef() const { return {T(8)}; }
private:
    struct Hidden { struct H { int h; }; };
public:
    typename Hidden::H hidden() const;
    typename Outer<T>::Hidden hidden2() const;
};

template <typename T> struct OfParameter {
    typename T::value_type of_parameter() const;
};

template <typename T>
typename Outer<T>::In make(const Outer<T>& o) { return o.own(); }
template <typename T>
typename Outer<T>::In::Q two_levels(const Outer<T>& o);

}
