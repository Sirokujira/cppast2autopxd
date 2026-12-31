---
paths: "src/**,tests/**"
---
# Python implementation rules (src/cppast2autopxd)

## Architecture (do not blur the layers)

```
compiledb.py (compile_commands.json -> parse flags)
parser.py (libclang AST -> IR)  ->  ir.py (dataclasses)  ->  emitter.py (pxd text)
              \-> typemap.py (C++ type spelling -> Cython type + cimports)
pyx_scaffold.py (IR -> starting-point .pyx; never overwrites, always
                 compiles — un-scaffoldable members become TODO comments)
```

- typemap is TEXTUAL and backend-agnostic; never import clang there.
- compiledb extraction keeps only parse-relevant flags (-I/-D/-std/
  -isystem/-isysroot/-target); explicit user values take precedence,
  database values append.
- New construct = parser lowers to IR + emitter renders + BOTH a text-level
  test (test_generate.py) and an E2E cython test (test_cython_compile.py).

## Cython grammar facts (proven by probes — do not re-litigate)

1. `const` and `except +` are separable ONLY by a per-function `nogil`.
   Measured against cython 3.2.9: `f() except + nogil const` and
   `f() nogil const` are accepted; `f() const except +`,
   `f() except + const` and `f() const nogil` are all syntax errors, and
   `f() nogil except +` compiles with a deprecation warning. This
   emitter puts `nogil` on the extern BLOCK, so it has no separator to
   use and `except +` wins, dropping the const (`emitter._one_signature`).
   The C++ implementation emits `nogil` per function and therefore keeps
   the const (`except + nogil const`, cpp/FEASIBILITY #54) — a fidelity
   difference, not a disagreement about the grammar.
2. `=*` is ONLY for template parameter defaults; C++ default arguments
   expand into overloads (`emitter._signatures`).
3. Methods returning non-const `T&` never get `except +` — the try/catch
   wrapper stores a by-value temp and writes through `&x[i]` are lost.
4. Nested declarations inside `cdef cppclass` drop the `cdef` keyword.
5. Anonymous unions/structs flatten into the parent (PCL point types).
6. A reserved name (`pass`, `import`, Cython's own `include`) is declared
   as `pass_ "pass"` (`names.declared_name`). Members take the bare C++
   name; functions, variables and unscoped enumerators need it qualified
   (`"ns::raise"`), because cython writes the quoted text verbatim. An
   `enum class` item ignores the quoted name, so it is skipped.
7. A `cdef struct` as a base class CRASHES cython, so a struct is promoted
   to `cppclass` once something in the same header derives from it.
8. A forward declaration is `cdef cppclass B` with NO body (`ir.Forward`);
   an empty body hides the later definition from everything in between.
   For a class template cython crashes on that form, so its definition is
   emitted at the forward declaration (`_hoist_template`), and enums too.
   Inside a class the form is the same, without `cdef`.
9. A typedef of a FUNCTION is `ctypedef void cb(int)`: the name goes before
   the parameters. cython then warns "'cb' redeclared"; it works.
10. A typedef that hides one of a base class (every PCL class's `Ptr`) is
   "redeclared", an error. It is left out and its uses are written out
   (`TypeMapper.aliases`).
11. A method named like a type hides the type from the declarations after
   it, so the emitter puts such methods last.
12. `object`, `api`, `packed`, `readonly`, `nogil`, `fused` and `cppclass`
   are fine as function names and unusable as type names
   (`names.RESERVED_AS_TYPE`).
13. `ssize_t` is built in, like `size_t`; posix.types does not have it.
14. `bint` is a C `int`: `bint*` for a `_Bool *` compiles and writes four
   bytes into one. C headers get libcpp's `bool` too, which works in C once
   `<stdbool.h>` is included; the emitter adds an extern block for that.

## Name resolution discipline

- Bare identifiers must resolve against `TypeMapper.known_names`/scopes;
  unknown names raise (parser warn-skips) — never pass through "on faith".
- A QUALIFIED name whose prefix is not a local namespace still resolves
  when its tail was cimported (`TypeMapper.imported_names`; a tail this
  header declares is another type: `std::exception` is not the library's
  own `exception`). That is
  the C++-shim case: a header in its own namespace whose signatures name
  the wrapped library's types (`pclcompat::CloudCallback::connect
  (pcl::PCDGrabber<pcl::PointXYZ>*)`). Cython has no qualification for
  cimported names, so the cimport IS the statement of what the bare name
  means. Unknown tails still raise.
- `Outer::X` resolves only to an X that the pxd declares in `Outer`
  (`TypeMapper.members`): not to a private, skipped or later one.
- Inside a class template libclang evaluates no enumerator and answers 0
  for each: a lone literal is read off the tokens, anything else gets no
  value (Cython then uses the C++ name).
- `typename X::Y` is written only where the pxd declares it
  (`_resolve_dependent`): `In.Q` inside the class that holds In,
  `Vec[T].Item` for another template. `Vec[T].In.Q` is a syntax error, and
  through a typedef (`V.Item`) cython is content but the C++ is wrong.
- The parser retries with the canonical spelling before giving up
  (`uindex_t` -> `unsigned int`).
- `--namespace` is an EXACT match (`pcl` does not cover `pcl::io`), and a
  value that selects nothing WARNS (`--namespace 'x' matched no extern
  block in this header`, the C++ tool's wording) instead of yielding an
  empty pxd silently. "Matched" means a block with declarations came
  out — a namespace holding only a using-directive or an alias warns
  too — and the check runs AFTER the macro pass, which can supply the
  file-level block by itself. The global namespace is spelled `""` in
  the API and reported as `'::'`.

## Environment

- Headers parse through a wrapper TU (`#include "..."`) so `#pragma once`
  works; the pip libclang wheel needs a clang install for builtin headers
  (auto-discovered; override with `CPPAST2AUTOPXD_RESOURCE_DIR`).
- On Windows both implementations define
  `_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH`: MSVC's STL static_asserts a
  minimum Clang (STL1000; Visual Studio 18 wants 22), so a runner image
  update alone turned every `<vector>`-including header into a parse
  error. A platform need goes in `_platform_args`, not in each
  consumer's config.
- `tests/test_real_pcl.py` auto-skips without a PCL install; when PCL is
  present it MUST stay green.
