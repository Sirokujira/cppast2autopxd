#pragma once
#include <stdint.h>
#include <vector>
typedef unsigned long ulong_t;
typedef unsigned char byte_t;
typedef void *ptr_t;
typedef const char *cptr_t;
typedef bool flag_t;
typedef int64_t wide_t;
typedef std::vector<int> ids_t;
typedef struct Own own_t;
typedef struct Plain plain_t;
typedef struct Handle_ *handle_t;
typedef int (*visitor_t)(int);
namespace app { typedef short count_t; }
namespace lib {
typedef int index_t;
struct Base { typedef unsigned size_type; };
struct Other { typedef long size_type; };
}
