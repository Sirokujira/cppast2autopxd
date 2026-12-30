// Shapes taken from headers in /usr/include whose output cython rejected.
#pragma once
#include <cstddef>
#include <exception>
#include <memory>
#include <string>
#ifndef _WIN32  // no ssize_t there
#include <sys/types.h>
#endif

// event2/http.h, yaml.h: a typedef of a function, not of a pointer to one.
typedef void (event_cb)(int code, void *user);
typedef int plain_cb(const char *text);

namespace real {

void on_event(event_cb *cb);

// utf8/checked.h: a class that shares its name with its std base.
class exception : public std::exception {
public:
    int code() const;
};

// openssl/ssl.h, libusb.h.
#ifndef _WIN32
ssize_t read_some(char *buffer, size_t count);
#endif

// pcl/type_traits.h: template parameters without a name.
template <typename, typename = void>
struct has_allocator {
    int value() const;
};

// pcl/point_representation.h: a typedef hiding the base class's.
template <typename T>
class Representation {
public:
    typedef std::shared_ptr<Representation<T>> Ptr;
    Ptr base() const;
};

template <typename T>
class DefaultRepresentation : public Representation<T> {
public:
    typedef std::shared_ptr<DefaultRepresentation<T>> Ptr;
    Ptr makeShared() const;
};

// libqhullcpp/QhullLinkedList.h: siblings that name each other.
template <typename T>
class LinkedList {
public:
    class const_iterator;
    class iterator {
    public:
        T value() const;
        bool operator==(const const_iterator &o) const;
        friend class const_iterator;
    };
    class const_iterator {
    public:
        const_iterator(const iterator &o);
        T value() const;
    };
    iterator begin();
};

// json/value.h: a member of a class that is not public.
class Value {
    class Key {
    public:
        int index;
    };

public:
    typedef std::shared_ptr<Key> KeyPtr;
    int size() const;
};

// json/allocator.h, z3++.h: a constructor template of a class template, and
// one defined outside its class.
template <typename T>
class Allocator {
public:
    template <typename U>
    Allocator(const Allocator<U> &other);
    template <typename U>
    U convert(int n);
    int size() const;
};

template <typename T>
template <typename U>
U Allocator<T>::convert(int n) {
    return U(n);
}

// z3++.h, flann/util/allocator.h: operators Cython cannot overload.
Value operator&&(const Value &a, const Value &b);
Value operator+(const Value &a, const Value &b);

}  // namespace real

void *operator new(std::size_t size, real::Value &pool);

// z3++.h: `object` is Python's, wherever Cython expects a type.
namespace real {
class object {
public:
    int context() const;
};
int object_id(const object &o);
}  // namespace real

// pcl/features/spin_image.h: a dependent type that shares its last name with
// a typedef of the class; and std::exception next to real::exception.
namespace real {
template <typename T>
class Cloud;

template <typename T>
class Feature {
public:
    typedef std::shared_ptr<Feature<T>> Ptr;
    typedef Cloud<T> CloudT;
    typedef typename CloudT::Ptr CloudPtr;
    void setInput(const CloudPtr &cloud);
    void setSurface(const typename CloudT::Ptr &cloud);
    Ptr clone() const;
};

void rethrow(const std::exception &error);
void report(const exception &error);
}  // namespace real
