// Typedefs from another header, written out as what they stand for (#80).
#pragma once
#include <vector>
#include "../input_options/foreign_types_other.h"

#define OTHER_RESTRICT __restrict

struct Own { int value; };
extern "C" { struct Plain { int value; }; }
int plain_value(plain_t *plain);

ulong_t checksum(ulong_t start, const byte_t *data, ulong_t size);
void copy(ptr_t to, const cptr_t from, const ptr_t third, ptr_t *slots);
flag_t is_open(wide_t offset);
ids_t find(const ids_t &from, lib::index_t first);
int own_value(own_t *own);
handle_t open_handle(void);
void visit(visitor_t visitor);
int depth(ptr_t OTHER_RESTRICT where);

struct Stream {
    byte_t *next;
    byte_t window[16];
    ulong_t total;
    handle_t handle;
};
typedef void (*progress_t)(ptr_t user, ulong_t done);

namespace app {
typedef enum { MODE_OFF, MODE_ON } mode_type;

// index_t is lib's in one class and its own in the other.
class Table {
public:
    using Index = lib::index_t;
    using count_t = app::count_t;
    count_t count_rows() const;
    lib::index_t rows() const;
    mode_type mode() const;
};
class First : public lib::Base { public: size_type count() const; };
class Second : public lib::Other { public: size_type total() const; };
}
