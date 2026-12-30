// What most headers in /usr/include do and a self-contained fixture does
// not: take types from other headers (#75-#77). Self-contained itself only
// as far as a C++ compiler needs.
#ifndef UNDECLARED_TYPES_H
#define UNDECLARED_TYPES_H
#include <cstddef>
#include <stdio.h>
#include <string>
#include <utility>
#include <vector>

// Boost.MPL's way to include, comment and all (#77)
#define UNDECLARED_STRING_(x) #x
#define UNDECLARED_STRING(x) UNDECLARED_STRING_(x)
#define UNDECLARED_OTHER ../input_options/undeclared_types_other.h /**/
#include UNDECLARED_STRING(UNDECLARED_OTHER)

// cppast crashed on the first field of what is included here (#76)
extern "C" {
#include "../input_options/included_inside.h"
int outer_function(struct Included *item);
typedef const double *samples_t;
typedef const char *(*finder_t)(const char *, void *);
extern const char *library_version(void);
typedef struct { int fd; } *handle_t;
handle_t open_handle(int fd);
struct Registers { int (*map)(int, void volatile **); volatile int state; };
}

// a name that ends in `const` is no `is_` with a const behind it
struct Flags { bool is_const() const; int bool_const(char const *name); int x_const; };
typedef int read_handler_t(void *data, int size);
struct Reader { read_handler_t *handler; };
typedef enum {
#define FIRST_CODE_ 7
#define CODE_(name, value) CODE_##name = value
    CODE_(ONE, FIRST_CODE_), CODE_TWO
} code_t;
code_t last_code(void);

static inline int swap_bytes(int value) { return value; }

namespace shop {

// Names of the other header: each line alone made cython reject the file.
other::Money price(int item);
void pay(const other::Money &amount, int times);
using namespace other;
Money total(int from, int to);
typedef Money Amount;            // and what names the typedef
Amount discount(int item);
int items();

// Known through another header, and part of Cython's own modules.
std::vector<std::pair<int, std::string>> labels(FILE *log);
void print(FILE *, const char * = nullptr);

template <typename T>
class Shelf {
public:
    typedef shop::Basket<T> Basket;    // hides the class it names
    typedef std::vector<T> Items;
    Shelf();
    Items items() const;
    Basket basket() const;
    T first(T fallback) const;
    friend class Money;
};

template <typename T, int N> class Grid {};
typedef Grid<int, 3> Grid3;

class Writer {
public:
    class Factory { public: int make() const; };
};
class FileFactory : public Writer::Factory { public: FileFactory(); };

union Attributes {
    struct Cache { int size; } cache;
    int raw;
};

}  // namespace shop

#endif
