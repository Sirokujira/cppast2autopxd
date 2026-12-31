// A derived class that redefines a typedef of its base (#82): the pxd can
// only declare the base's, so every other use has to be written out.
#pragma once

class Pt { public: int x; };

class Base {
public:
    typedef Pt ChildType;
    typedef int Handler;
    ChildType **begin();
};

class Mid : public Base {
public:
    typedef Base ChildType;
    typedef void (*Handler)(int);
    ChildType **begin();
    const ChildType *const *cbegin() const;
    void on(Handler h);
};

class Leaf : public Mid {
public:
    ChildType *get();
    void again(Handler h);
};

class Side : public Base {
public:
    enum Kind { C, D };
    typedef Kind ChildType;
    ChildType kind();
};

template <class T> class TBase { public: typedef T Value; Value v(); };
template <class T> class TMid : public TBase<T> { public: typedef T *Value; Value w(); };
class TLeaf : public TMid<int> { public: Value both(Value a); };

Mid::ChildType **mid(Mid *m);
const Mid::ChildType *const *cmid(const Mid *m);
Leaf::ChildType *leaf(Leaf *m);
Side::ChildType side(Side *m);
Base::ChildType **plain(Base *m);
void off(Leaf *m, Leaf::Handler h);

// A pointer to const pointers is not a pointer to pointers.
const char *const *names(char *const *list, Pt *const &r, int *const top);
