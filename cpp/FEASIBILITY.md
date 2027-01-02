# C/C++ → `.pxd` auto-generation — feasibility & status

Goal: generate Cython `.pxd` declaration files from C/C++ headers, using
**cppast** (libclang) for parsing, validated against real libraries (PCL /
draco). This records what works today, the environment, and the gaps.

## TL;DR

- **Environment + build: working** on macOS arm64 via CMake (`./bootstrap.sh`).
  See [README_macos.md](README_macos.md).
- **Generation: working and Cython-validated** for plain C, C++, and **templated
  C++** headers — every committed fixture's `.pxd` is verified to compile with
  real Cython (`cython --cplus`), not just eyeballed.
- **Proven on a REAL library**: [miniz 3.0.2](https://github.com/richgel999/miniz)
  (unmodified, 117-function compression API) → generated `.pxd` (whole file
  Cython-valid) → `miniz_py` extension that imports and round-trips real data,
  with `mz_crc32` matching `zlib.crc32` and output readable by `zlib.decompress`.
  See [examples/minizpkg](examples/minizpkg) / [examples/README.md](examples/README.md).
- **Importable Python package: proven** — `build_ext` and `pip install .` (PEP
  517) both produce an importable module; see [examples/](examples/).
- **`.pyd`: out of scope** — a `.pyd` is a *compiled* Windows extension (DLL),
  the output of compiling Cython/C++, not something generated from C++ source.
- **Un-cimportable std constructs: handled** — declarations touching std
  iostreams (e.g. free `operator<<(std::ostream&, …)`) are now dropped as
  `# skipped:` comments so the rest of the file stays valid; the fetched
  draco `status.h` passes `[cython OK]`.
- **Linux: working** — builds against distro LLVM (verified Ubuntu 24.04 +
  LLVM 18, current upstream cppast); `bootstrap.sh` auto-detects
  `llvm-config`/`llvm-config-N` when Homebrew's keg is absent.
- **PCL point types: working** — anonymous unions/structs flatten into the
  enclosing record (committed gating fixtures `pcl_point_types.h` /
  `pcl_point_cloud.h`, both `[cython OK]`).

## Verified results (`./run_tests.sh`)

All twelve committed fixtures generate AND pass Cython validation (a `cython`
binary on `PATH`, or `CYTHON=/path`, enables the `[cython OK]` check):

```
OK    c_api                           708 bytes  (21 AST visits)  [cython OK]
OK    coverage                       1345 bytes  (66 AST visits)  [cython OK]
OK    member_templates                438 bytes  (25 AST visits)  [cython OK]
OK    pcl_header                      469 bytes  (16 AST visits)  [cython OK]
OK    pcl_message                     800 bytes  (35 AST visits)  [cython OK]
OK    pcl_point_cloud                 939 bytes  (32 AST visits)  [cython OK]
OK    pcl_point_types                1192 bytes  (115 AST visits)  [cython OK]
OK    simple                          824 bytes  (33 AST visits)  [cython OK]
OK    smart_returns                   805 bytes  (29 AST visits)  [cython OK]
OK    statuslike                      621 bytes  (25 AST visits)  [cython OK]
OK    templates                       705 bytes  (34 AST visits)  [cython OK]
OK    vectord                         821 bytes  (23 AST visits)  [cython OK]
```

(`tests/input/draco/status.h`, a fetched/gitignored real header, is generated
and checked too but is informational — see limitations below.)

Two further gating blocks run after the fixture list: `options`, which
composes `--extra_cimport` / `--typemap` / `--config` across a
cross-cimporting pair (#51, #52), and `emit_modes`, which generates one
fixture twice to cover `--extern_from` / `--except_plus` / `--no_nogil`
(#54). Both end in the same `[cython OK]` gate.

### C++ — `tests/input/simple.h` → `tests/output/simple.pxd`

Actual output (abridged):

```cython
cdef extern from ".../simple.h" namespace "demo":
    cdef enum Color:
        RED = 0
        GREEN = 1
        BLUE = 2
    cdef enum Mode:
        Fast
        Slow
    cdef struct Point:
        float x
        float y
        int32_t id
    int add(int a, int b) nogil
    double distance(demo::Point const& a, demo::Point const& b) nogil
    cdef cppclass Shape:
        Shape()
        explicit Shape(double area)
        double area() const nogil
        void set_area(double a) nogil
        virtual int sides() const nogil
    ctypedef int(*compare_fn)(void const*, void const*)
```

The namespace block, enums, struct + fields, the class as `cdef cppclass` with
its public methods, and the function-pointer typedef are all emitted. Standard
headers are remapped to `from libc.stdint cimport ...`. Enum members carry their
`= value`, free functions and methods keep their return type, and `const` /
pointer / parameter spacing is normalized into valid Cython.

### C — `tests/input/c_api.h` → `tests/output/c_api.pxd`

`extern "C"` structs/enums + the three functions
(`vec3_add`, `vec3_dot`, `buffer_size`) are emitted, with
`ctypedef vec3 vec3` / `ctypedef status status` for the C typedef-struct idiom.

### Templated C++ — `tests/input/templates.h` & `vectord.h`

Template classes and free function templates emit as parametrized Cython
declarations. From `vectord.h` (modeled on draco's `core/vector_d.h`):

```cython
cdef extern from ".../vectord.h" namespace "draco":
    cdef cppclass VectorD[ScalarT, dimension_t]:
        ctypedef ScalarT Scalar
        ctypedef VectorD[ScalarT, dimension_t] Self
        VectorD()
        VectorD(Scalar const& c0, Scalar const& c1)
        Scalar& operator[](int i) nogil
        Self operator-() const nogil
        Scalar Dot(Self const& o) const nogil
        int dimension() const nogil
```

Single- and multi-parameter template classes (`Vector3[T]`, `Array[T, N]`),
methods returning the template type (`Self`), `const&` parameters, operators,
member typedefs with template arguments (`Foo<A, B>` → `Foo[A, B]`), and free
function templates (`T clamp(T v, T lo, T hi)`) are all handled. cppast emits a
`class_template_t` proxy wrapping the real `class_t`; the generator emits the
parametrized line once from the proxy and skips the duplicate inner class.

## Critical fix found during bring-up (macOS)

Homebrew's libclang has **no default macOS SDK sysroot**, so cppast's
preprocessing can't find `<stdint.h>`/`<string>` and the parsed AST comes back
**empty** (0-byte `.pxd`, no error). Fixed by exporting `SDKROOT` (via
`xcrun --show-sdk-path`) in `main.cpp` on `__APPLE__`. Reproduce the underlying
issue: `clang++ -E -std=c++14 tests/input/simple.h` fails with
"'stdint.h' file not found"; `-isysroot "$(xcrun --show-sdk-path)"` fixes it.

## Fixed emission bugs

All corrected and **verified by compiling the output with Cython**:

1. ~~enum values printed `RED 0`~~ → `RED = 0` (negatives kept: `= -1`).
2. ~~return types dropped (`cdef add(...)`)~~ → `int add(int a, int b)`, etc.
3. ~~`const`/pointer/param mangling (`voidconst*`, `area()const`, `a,int b`)~~ →
   `void const*`, `area() const`, `a, int b`.
4. ~~`from libc.stddef cimport stddef`~~ → actual symbols; `size_t` comes only
   from `libc.stddef` (it is *not* in `libc.stdint`); imports de-duplicated.
5. ~~templates not modeled~~ → template classes (`Vector3[T]`, `Array[T, N]`),
   free function templates (`T clamp[T](...)`), template-argument typedefs
   (`Foo<A, B>` → `Foo[A, B]`).
6. ~~namespace header missing for a namespace's only child~~ → emitted on both
   visitor paths.
7. ~~`demo::Point` qualified inside the namespace block~~ → unqualified `Point`;
   the enclosing `ClassName::` scope is also stripped (`Status::Code` → `Code`).
8. ~~`explicit` / `virtual` keywords~~ → stripped (invalid in `.pxd`).
9. ~~`= default` / `= delete`~~ → stripped; ~~`std::string`~~ → `string`.
10. ~~class-nested enum `ctypedef enum EnumTypeNameReplace ::C::E` / `EnumDef_X
    "::X`~~ → clean `enum Code:` (no `cdef` inside a cppclass) with plain members.
11. ~~`from libc.* cimport` interleaved with / inside `cdef extern from`~~ →
    hoisted to module top-level, de-duplicated by symbol, left-trimmed; empty
    `cdef extern from` blocks dropped; extern-from uses the header **basename**,
    not an absolute path.
12. ~~`#include <ostream>` → invalid `cimport <ostream>`~~ → non-mappable
    includes are skipped.
13. method modifier order `const nogil` → `nogil const` (Cython's order).
14. east-const → west-const (`T const&` → `const T&`), required by Cython.

### Found & fixed by running on the real miniz header

15. ~~bogus `from libc.<m> cimport <m>`~~ (e.g. `from libc.time cimport time`) →
    dropped, while valid C++ STL imports like `from libcpp.string cimport string`
    are kept.
16. ~~opaque/forward-declared struct (`struct X;`) → empty `cdef struct X:`~~ →
    a `pass` body is inserted.
17. ~~struct members not normalized~~ → members run through the same spacing
    pass (`unsigned char const* x` → `const unsigned char* x`).
18. ~~pointer typedef lost its `*` / kept pointer-const~~ → `typedef void* P`
    keeps `*`; `typedef void *const P` drops the meaningless const.
19. ~~duplicated typedef RHS (`unsigned long unsigned long mz_ulong`)~~ → fixed.
20. ~~top-level const on by-value params (`mz_uint32 const flags`)~~ → dropped.
21. ~~anonymous `typedef enum/struct { ... } Name;` left `Name` undefined~~ →
    the typedef name is attached to the otherwise-anonymous block.
22. curated symbol imports added for `time.h` (`time_t`) and `stdio.h` (`FILE`).

### Coverage pass (driven by `tests/input/coverage.h`)

23. ~~global/namespace variables emitted `extern int g;` (storage class + `;`)~~ →
    `int g` (storage keywords + trailing `;` dropped, run through normalization).
24. ~~static methods left a stray space, mis-aligning `@staticmethod`~~ → the
    space after `static` is dropped so the decorator and method align.
25. ~~redundant `ctypedef X X` self-typedefs leaked~~ → dropped in post-process.
26. ~~struct of only bit-fields collapsed to `pass`~~ → bit-fields emit as plain
    fields (`unsigned int a : 1` → `unsigned int a`; Cython has no width syntax).
27. `do_write_reference` wired to `ReferenceGenerator` (was a commented-out stub
    with the wrong signature) — completes the `generator/*` token architecture;
    `ReferenceGenerator` derives from `TokenGenerator` so existing matches hold.

### Robustness pass (Linux bring-up + PCL/draco real headers)

28. ~~anonymous nested `cdef union :` / `cdef struct :` (PCL point types)~~ →
    flattened into the enclosing record (header dropped, body dedented,
    applied repeatedly for nested unions-in-unions).
29. ~~free `operator<<(std::ostream&, …)` invalidated the whole file~~ → any
    declaration touching std iostream types is dropped as a `# skipped:`
    comment (curated deny-list; Cython ships no libcpp.ostream).
30. ~~move ctors / `T&&` emitted (Cython warns, un-callable)~~ → dropped as
    `# skipped:` comments.
31. ~~`bool` used without `from libcpp cimport bool` (silently resolved to
    Python bool; breaks the C++ compile of calling code)~~ → the import is
    added whenever a word-boundary `bool` appears in the body.
32. ~~`<cstdint>` (and transitive) stdint types missed the include-directive
    import mapping~~ → symbol-driven pass imports every stdint type actually
    used from `libc.stdint`.
33. ~~template angle brackets only converted at some sites
    (`ctypedef shared_ptr[PointCloud<PointT>]`, `vector<PointT> points`)~~ →
    a whole-file depth-counting pass converts every remaining template
    `<...>` to `[...]` (identifier-adjacent, `operator<`/`<<` untouched).

### Real-PCL pass (driven by `tests/input/pcl_header.h`, mirroring `pcl/PCLHeader.h`)

34. ~~member typedefs emitted inside `cdef struct` bodies (Cython rejects
    `ctypedef` there)~~ → a struct whose body contains member typedefs is
    promoted to `cdef cppclass` (the construct is C++-only, so promotion is
    safe; matches the Python implementation on `pcl/PCLHeader.h`).
35. ~~C++11 default member initializers leaked (`uint32_t seq=0`)~~ → field
    lines inside record bodies truncate at the first top-level `=`; enum
    members (`RED = 0`) and method declarations are untouched.
36. ~~libcpp.memory imports were include-driven: `<memory>` imported all of
    `unique_ptr`/`shared_ptr`/`weak_ptr` (unused noise), while `shared_ptr`
    arriving only transitively got no import at all~~ → symbol-driven pass
    (same shape as #32): scan the final body for word-boundary uses, add the
    missing, drop the unused.
37. ~~enclosing-class scope was deleted everywhere (`PCLHeader::Ptr` →
    bare `Ptr`), leaving namespace-scope aliases to a member typedef
    (`using HeaderPtr = PCLHeader::Ptr;`) undefined~~ → converted to
    Cython's dot spelling (`PCLHeader.Ptr`), verified valid both at
    namespace scope and inside the class's own body, so #7's inside-class
    case still compiles (`Status.Code get()`).
38. ~~paren-shaped default member initializers leaked broken text silently
    (`int z = int(3);` → `int z=int(3)`, cython FAIL with no `# skipped:`)~~
    → #35's signature guard refined from "any line containing `(`" to
    "a `(` BEFORE the first top-level `=`": a leading paren marks a
    signature whose `=` is a default argument (left untouched), a paren
    after the `=` is just initializer expression and truncates. Found by
    the pxd-reviewer probing #35's escape hatch; covered in coverage.h.
39. ~~method and constructor signatures lost concrete template arguments
    (`std::shared_ptr<Res> build();` → `shared_ptr[] build()`, cython
    FAIL; free functions were unaffected)~~ → the member-function and
    constructor token loops rebuilt `<...>` keeping ONLY the class's own
    template parameter names; the filter is deleted and template text
    flows through verbatim for the #33 whole-file angle→square pass to
    convert (nested args and `operator<` already handled there). The
    east-const backscan learned the `<...>` spelling too — cppast
    tokenizes `const Vector3<T>&` east-const, and at conversion time #33
    has not run yet, so both bracket alphabets must balance. PCL hits
    the method shape constantly (`makeShared()`, `getInputCloud()`);
    fixture: smart_returns.h.
40. ~~#38's `=`-before-`(` rule truncated operator NAMES: inside a record
    body, `bool operator>=(...)` hit the `=` of `>=` before any `(` and
    emitted a silently-broken `bool operator>` (same for `<=`, `==`, and
    copy assignment `operator=`)~~ → only a LONE `=` counts as an
    initializer: compound-token neighbours (`<>!+-*/%&|^=` before, `=`
    after) and a preceding `operator` word mark a signature. Found by the
    pxd-reviewer probing #39; operator family added to smart_returns.h.
41. ~~a template struct emitted `cdef struct Box[T]:` — Cython rejects
    template parameters on `cdef struct`~~ → the #34 promotion pass also
    promotes any struct header carrying template brackets (a template
    struct is C++-only, so `cdef cppclass` is always right); covered in
    templates.h, matching the Python implementation.

### Real-PCL message-header pass (`tests/input/pcl_message.h`)

Mirrors PCLPointField.h / PCLPointCloud2.h / PolygonMesh.h. The sweep of
nine real PCL 1.14 headers went from 1/9 to 2/9 `[cython OK]`
(PCLHeader, point_types — an earlier 3/9 claim here was a stale-file
artifact in the sweep harness, caught by the pxd-reviewer). The
remaining failures are the two families recorded under limitations
below: cross-header names (1b) and member function templates (1c).

42. ~~enum member names were REPLACED by identifiers inside their own
    value expressions (`BOOL = traits::asEnum_v<bool>` emitted a member
    named `bool` — qualified pieces arrive as reference tokens, which is
    why only some members broke)~~ → the FIRST identifier is the member
    name; non-literal values already drop, leaving a valid bare member.
43. ~~a nested `cdef enum` header inside a #34-promoted struct~~ → the
    promotion strips `cdef ` from every deeper block header (Cython drops
    the keyword on declarations nested in a cppclass).
44. ~~globally-qualified self references (` ::pcl::PCLField` — PCL's own
    spelling) left a dangling `::` after namespace-prefix removal~~ →
    stripNamespaceQualifiers tries the `::`-prefixed form of each prefix
    first.
45. ~~`operator+=` (PolygonMesh concatenation) and `std::bitset` members
    (point_types.h) emitted verbatim, cython FAIL~~ → both skip with a
    reason: compound-assignment operators and `->` are inexpressible in
    Cython; `bitset` joins the no-libcpp-module deny list.
46. ~~`#include <algorithm>` produced `from libcpp.algorithm cimport
    algorithm` — an unresolvable import~~ → the #15 bogus-self-import rule
    now covers `libcpp.` for the modules verified with the real cython
    compiler to export no self-named symbol (algorithm, cast, functional,
    limits, memory, typeindex, typeinfo, utility); string/vector/map/pair
    and the other self-named modules stay importable.
47. ~~a nested namespace corrupted everything after it: the extern-from
    header drained `namespaceStack` in reverse (`"traits::pcl"`), the
    namespace_t branch also ran on EXIT events (doubling every name once
    the drain stopped absorbing duplicates), and namespace exits then
    over-decremented the indent, dropping the extern header entirely~~ →
    the header is built from `currentNamespaceNames` (outermost first,
    non-destructive), namespaces push on ENTER only and pop on exit,
    `container_start` re-arms at every namespace boundary so siblings
    after a nested namespace open a fresh correctly-qualified block, and
    namespace exits no longer touch the indent.
48. ~~member FUNCTION templates emitted without their parameter list
    (`template <typename T> T& at(...)` in PCLPointCloud2 became a bare,
    undefined `T`)~~ → the function_template_t proxy already captured the
    parameter names for FREE functions; the member-function token loop now
    consumes them the same way, emitting `T& at[T](size_t i)` — verified
    declarable AND callable (`blob.at[int](0)`) with the real cython
    compiler. The Python implementation used to warn-skip these on a
    "not declarable in Cython pxd" claim the same probe disproves, so it
    now lowers them too (`ir.Method.template_params`); packs and template
    template parameters still warn-skip.
49. ~~a struct whose only C++-ness is its METHODS stayed `cdef struct`,
    where Cython rejects a `const`-qualified method — emitted silently
    broken (`Ops operator+(...) nogil const`)~~ → the #34 promotion also
    triggers on a method-like body line (parens, not `(*` — function
    pointer fields stay fields), matching the Python implementation's
    cppclass output for the same header. Fixture: member_templates.h.
50. ~~constructor templates broke both implementations differently after
    #48: the C++ proxy's captured parameter names were never consumed by
    the constructor path, so the NEXT plain member emitted a phantom list
    (`int plain[U](int x)`); the Python lowering emitted a nonexistent
    `void Wrap[U](...)` method silently~~ → `Wrap[U](const U&)` is a
    cython syntax error (compiler-verified), so both sides now skip with
    a record — `# skipped: ... (constructor template not declarable in
    Cython)` / a parser warning — and the C++ side clears the pending
    params (also curing a pre-existing leak into following free
    functions). Found by the pxd-reviewer. En route: the constructor
    access gate said `!isClassAccessPublic` where the method path says
    `!isClassAccessPublic && isClass`, so every STRUCT constructor was
    silently dropped (structs are public by default and the flag only
    turns true on an explicit access specifier) — struct ctors now emit.
    Also from that review: #49's promotion legitimately converts
    coverage.h's `Defaults` (it carries `set_z(...)`) as well as
    pcl_message's `PCLMesh` — both stay `[cython OK]`.
51. ~~cross-header names did not resolve (limitation 1b): a type declared
    in a SIBLING header emitted bare and cython rejected it — the single
    family behind five of the seven sweep failures~~ → two repeatable CLI
    options mirroring the Python implementation's design: `--extra_cimport
    "from PCLHeader cimport PCLHeader"` seeds the hoisted import list
    (the cimport IS the statement of what the bare name means; wins the
    by-symbol dedup), and `--typemap uindex_t=uint32_t` substitutes a
    spelling word-boundary-wise across the final body BEFORE the
    symbol-driven import passes, so the target picks up its own stdint
    import automatically (a target needing another module pairs with
    --extra_cimport). Gating fixtures live in tests/input_options/ with
    their own run_tests.sh block (a cross-cimporting pxd PAIR must
    compile); the plain fixture loop never sees them. With the options
    composed, the real-PCL nine-header sweep goes **2/9 → 8/9**: every
    message header (PCLHeader, PCLPointField, PCLImage, ModelCoefficients,
    Vertices, PCLPointCloud2, PolygonMesh) plus point_types generates a
    mutually-cimporting `[cython OK]` set; only types.h (template
    metaprogramming) remains out of scope.
52. ~~that 8/9 sweep existed only as a hand-composed one-off: nothing in
    the repo reproduced it, so it could regress unnoticed, and every
    caller had to retype the same flags~~ → `--config <file>` reads the
    repeatable options from a file (`key = value`, keys ARE the CLI names,
    value verbatim after the first `=`, `#` comments and blank lines
    ignored; entries APPEND to command-line ones). Unopenable file,
    missing `=`, or unknown key each fail with a located message and exit
    1 — never a silently ignored line. `tests/sweep_real_pcl.sh` then
    turns the sweep into an artifact: it discovers PCL through `PCL_ROOT`
    or the usual include roots, AUTO-SKIPS where there is none (exit 0)
    and GATES where there is one, and `run_tests.sh` runs it — the C++
    counterpart of the Python side's `tests/test_real_pcl.py`. Committed
    config: `tests/configs/pcl_messages.conf`.
    Fixing the sweep exposed one silent trap the CLI shared: a typemap
    written `A = B` (rather than `A=B`) produced a FROM with a trailing
    space, which can never match a word-boundary token, so the
    substitution silently did nothing. FROM/TO are now trimmed, and an
    empty FROM warns.
    The pxd-reviewer then found seven defects in that new surface, all
    fixed here: `--config <dir>` opened successfully on libstdc++ and read
    zero lines, so every rule was silently dropped with exit 0 (badbit is
    now checked — the exact claim "a typo is never a silently ignored
    rule" had been false); a repeated `--config` kept only the last file
    (the option is a vector now, like its siblings); a trailing `#` was
    swallowed into the value, and an `extra_cimport` comment even reached
    the generated pxd with cython accepting it (a `#` in a value is now a
    located error); `run_tests.sh` guarded the sweep with `-x` while
    invoking it through `bash`, so a checkout that drops the exec bit
    removed the new gate with a green run (`-f`, plus a loud line when the
    script is absent); a generation failure pointed at a log the EXIT trap
    had already deleted (the tail is echoed instead); an unchecked
    `mktemp -d` wrote generated files into the filesystem ROOT; and a set
    but unusable `PCL_ROOT` fell through to the system glob, reporting a
    green sweep for the wrong PCL (it is authoritative now — including the
    include-root spelling `PCL_ROOT=/usr/include/pcl-1.12` — and a
    mismatch exits 1).

53. the Python package gained a `cppast` BACKEND (`generate_pxd_cppast`,
    `--backend cppast`): one header delegated to this binary, with options
    mapped onto its flags and both diagnostic streams — stderr `warning:`
    lines and every `# skipped:` comment — surfaced as
    `GenerationResult.warnings`, so the never-silent contract crosses the
    delegation boundary. Deliberately a delegation, not the IR-level
    AST-dump parser the docs once imagined: this tool's emission is a
    token pipeline with no externalizable IR.
54. ~~that backend could not serve the downstream pipeline it was built
    for: python-pcl_skbuild parses SELF-CONTAINED MIRROR headers but the
    generated pxd must name the REAL PCL include path, and this tool
    always wrote the parsed file's basename — so every pxd it produced
    declared `cdef extern from "voxel_grid.h"` and the C++ compiler could
    never find it. `nogil` was likewise hard-coded on and `except +` had
    no spelling at all, so a C++ exception crossing the boundary
    terminated the process~~ → `--extern_from PATH` (also accepted as an
    `extern_from = ` config key, single-valued, a second one is a located
    error), `--except_plus` and `--no_nogil`, the counterparts of the
    Python emitter's `extern_from` / `except_plus` / `nogil`. The `except
    +` placement follows two rules, both established by running the real
    cython compiler rather than from memory:

    | spelling | cython |
    |---|---|
    | `f() except + nogil const` | **OK** |
    | `f() nogil const` | **OK** |
    | `f() except +` | **OK** |
    | `f() const except +` | error |
    | `f() except + const` | error |
    | `f() const nogil` | error |
    | `f() nogil except +` | OK, but deprecated ("nogil should appear at the end") |

    So `const` is legal only AFTER `nogil`, and `except +` only before it:
    `except + nogil const` is the one accepted spelling of a const method,
    and under `--no_nogil` there is no separator, so exception propagation
    wins and the `const` is dropped (the same trade-off the Python emitter
    makes). Independently, a MUTABLE-REFERENCE return (`T&`, including
    `operator[]`, `at`, `front` and member function templates) is exempt:
    cython's try/catch wrapping stores the result in a by-value temporary,
    so `except +` there would silently hand out a reference to a copy —
    which is why cython's own `libcpp` declarations omit it too. A
    `const T&` return is by-value safe and does take it.
    Verified against the pipeline: `pcl_point_cloud.h` generated with
    `--extern_from pcl/point_cloud.h --except_plus --no_nogil` is
    line-for-line the committed `src/pcl/pxd/point_cloud.pxd` of
    python-pcl_skbuild apart from the order of two cimport lines.
    Gating fixture `tests/input_options/emit_modes.h`, generated in both
    modes and checked by CONTENT (a silently missing `except +` would
    still cython-compile) as well as by the cython gate.

55. ~~#54 shipped with five silent misfires, four of them found by the
    pxd-reviewer probing it and one by generating all 68 of
    python-pcl_skbuild's mirror headers through the tool~~:

    * **`<` in an operator NAME read as an open angle bracket.** By the
      time the `except +` pass runs, #33 has rewritten every template
      `<...>` to `[...]`, so the only `<` left in a declaration IS an
      operator — and counting it made `operator<` / `operator<=` look
      like they had no parameter list at all. They were skipped in
      silence while `operator>=` one line below got its `except +`: one
      comparison operator would `std::terminate` on a C++ exception and
      its neighbour would propagate it. Visible on the already-committed
      `smart_returns.h`, and invisible to both gates because the output
      still compiles. → the angle counter is gone.
    * **the `operator()` special case had no left token boundary**, so
      any identifier ENDING in `operator` (`myoperator(int)`) matched
      and was skipped the same way. → `operator` must start a token.
    * **function-pointer FIELDS took `except +`** (`int(* fp)(int, int)
      except +`), which stops stating the member's type and disagreed
      both with the libclang emitter and with this tool's own handling
      of `ctypedef void(*H)(int)`. → a `(` followed by `*` is a
      declarator, not a parameter list.
    * **`--extern_from ""` lost to the config key**, so the flag
      documented as winning quietly lost; presence is tested now, and an
      empty value is refused on BOTH routes. A `"` in the value closed
      the Cython string early and emitted broken text at exit 0 — the
      same class of trap as a `#` in a config value — so it is refused
      too.
    * **the option parser split every repeatable value on commas**
      (cxxopts' `CXXOPTS_VECTOR_DELIMITER`), so
      `--extra_cimport "from m cimport A, B"` arrived as two entries and
      the second reached the pxd as a stray indented line: invalid
      Cython, exit 0, no warning. That is the multi-symbol form
      python-pcl_skbuild's config uses in five places, and a `--typemap`
      TO like `vector[pair[int, int]]` broke identically. → the
      delimiter is disabled; nothing here ever means a comma-separated
      list, since every repeatable option is passed once per value.

    All five were silent — no stderr, no `# skipped:` comment — which is
    why the fixture now asserts by CONTENT and `cross_base.h` grew a
    second exported name so the options block cimports two symbols. Each
    assertion was mutation-tested: reverting a fix and rebuilding turns
    the block red (`operator-lt operator-le name-ending-in-operator
    function-pointer-field`, and `multi-symbol --extra_cimport was
    split`).

56. ~~generating all 68 of python-pcl_skbuild's mirror headers through
    this tool produced pxd that cython rejected, for four unrelated
    reasons — the last barrier between the delegation backend and the
    real pipeline~~:

    * **foreign-namespace qualifiers survived** (limitation 2c).
      `stripNamespaceQualifiers` removes the namespaces being EMITTED, so
      a shim in `pclcompat` naming `pcl::CropBox` emitted
      `pcl::CropBox[pcl::PointXYZ]`, and `::` is not Cython. → a pass
      resolves a qualified name whose TAIL is already known — cimported
      (including via `--extra_cimport`) or declared in this file — to that
      bare name, which is how the Python implementation handles it:
      Cython has no qualification for a cimported name, so the cimport IS
      the statement of what the bare name means. An UNKNOWN tail is not
      guessed at; it becomes a `# skipped:` comment naming the reason.
      This also required tracking every name a cimport line brings in:
      the dedup key is its last token, so `cimport PointXYZ, Normal` had
      only ever registered `Normal`.
    * **any identifier CONTAINING `const` was corrupted.**
      `normalizeDeclSpacing` searched for the substring, so `reconstruct`
      became `re ruct` (a space inserted either side, then
      `dropValueParamConst` ate the middle), `constant_value` became
      `ant_value` and `const_pointer` became `const _pointer` — silently,
      in output cython then rejected. → the scan respects word
      boundaries, and the `const<letter>` direction is gone entirely: it
      cannot be told from `constant_value` / `constructor` /
      `const_pointer`, and libclang prints the keyword with a separator
      anyway, so there was nothing real to recover there.
    * **Python keywords used as parameter names.** `in` is a legal C++
      name (PCL's transform shims use it) and a syntax error in a pxd. →
      suffixed with `_`, as the libclang emitter does.
    * **C++ default arguments.** A pxd cannot carry one, and `=*` — the
      .pyx spelling — is rejected inside `cdef extern` too (probed: it is
      only for template parameter defaults). → they expand into one
      declaration per callable arity, matching the libclang emitter, so a
      caller can still omit them.

    Measured on the pipeline, generating every header with its own
    config (extern_from, extra_cimports, typemap, `--except_plus
    --no_nogil`): **68/68 now compile under cython** with the siblings on
    the include path — 0 before this entry — and 57 of the 68 are
    line-for-line the committed libclang output (4 exactly, 53 modulo
    cimport order). Gating fixture `tests/input_options/name_resolution.h`
    plus `tests/configs/name_resolution.conf` cover all four rules and
    the skip path.

    The 11 that still differ do so benignly and all compile: this tool
    drops a `const` on a BY-VALUE parameter where the Python one keeps it,
    it keeps a namespace-scope constant's initializer (`int X=1`) where
    the Python one emits `const int X`, and enum member values follow #42.
    One real fidelity gap remains there — a function-pointer `ctypedef`
    loses its parameter names and its `shared_ptr` wrapper
    (`void(*Fn)(PointCloud[PointXYZ], void*)` for
    `void(*)(shared_ptr<PointCloud<PointXYZ>>, void*)`) — recorded as
    limitation 2d.

57. ~~#56 shipped with five defects, one of which INVERTED the never-silent
    rule it was meant to serve~~ (found by the pxd-reviewer):

    * **a glued prefix was silently deleted, producing a WRONG TYPE.** A
      function-pointer typedef's parameter list dropped its template
      brackets, so `void(*)(shared_ptr<pcl::PointCloud<pcl::PointXYZ>>,
      void*)` emitted `shared_ptrpcl::PointCloud[pcl::PointXYZ]` — which
      cython rejected loudly. #56's resolution pass then widened left over
      `shared_ptrpcl` and "resolved" it to `PointCloud`, giving a pxd
      cython ACCEPTS and `g++` rejects at the call site (`invalid
      conversion from void(*)(PointCloud, void*)`). A loud failure became
      a silent one. → fixed at the source: inside a function-pointer
      typedef's parameter list the `<`/`>` now become `[`/`]` like
      everywhere else, so the name is never glued and the pass has nothing
      to mis-resolve. `compat/grabber_callback.h` now emits
      `shared_ptr[PointCloud[PointXYZ]]`, matching the libclang output but
      for the parameter names.
    * **a `::` with no qualifier NAME before it glued the tail.** After the
      angle->square pass a dependent name reads `vector[int]::iterator`;
      `]` is not an identifier character, so the left-widening found
      nothing, deleted just the `::`, and emitted `vector[int]iterator` —
      invalid, with no skip comment. → resolution requires a leading
      segment; otherwise the declaration skips with its reason.
    * **pass order lost declarations whose only `::` was in a DEFAULT.**
      `float lo = -std::numeric_limits<float>::max()` (how real
      `pcl/io/pcd_io.h` is written) made the skip pass comment out a
      declaration whose parameter types were all expressible — the
      offending text is deleted a few passes later. → default expansion
      moved ahead of the qualified/skip passes.
    * **the local-name harvest saw only classes**, so `typedef` / `using` /
      `union` names declared in the very same pxd were reported
      unresolvable and dropped.
    * **the keyword rule was parameter-only**, so a DATA MEMBER named `in`
      or `lambda` (ordinary C++) reached cython as an "Empty declarator"
      and failed the whole file, silently.

    The 68-header measurement is unchanged at 68/68 compiling and 57/68
    line-for-line, but now with **zero `# skipped:` comments** — nothing is
    dropped, loudly or otherwise. `name_resolution.h` grew a case for each
    defect; every assertion was checked to fail without its fix.

58. ~~batch `--config` mode was libclang-only, so a config-driven pipeline
    (python-pcl_skbuild's `generate.py`) could not be pointed at this
    tool at all — the last of the reasons listed under limitation 2b~~ →
    `--namespace NS` (repeatable; also a repeatable `namespace = ` config
    key) keeps only the `cdef extern from ... namespace "NS"` blocks named,
    with the Python filter's EXACT-match semantics: `pcl` keeps `pcl` but
    not `pcl::io` (that config writes `namespaces = ["pcl::io"]` for
    pcd_io.h on purpose), and the file-level block is `::` — the C++
    spelling of the global namespace — or an empty config value. It runs
    before import hoisting, so the cimports interleaved with a dropped
    block go with it. On the Python side `generate_pxd_cppast` gained
    `namespaces`, `run_config` a `backend=` parameter that sends every job
    through the delegation backend (a typemap entry's `cimport` becomes an
    `--extra_cimport`; a job carrying `include`/`exclude`, `pyx_scaffold`,
    C mode, `compile_db`, `extra_args` or `macros = false` is a
    `ValueError` naming the job and the option, never a fall-back), and
    the CLI's `--config` + `--backend cppast` refusal is gone.
    One trap found on the way: cxxopts DROPS an empty argument before
    storing it, so `--namespace ""` arrived as no entry at all, and an
    empty list means "no filter" — the caller asked for the file-level
    block only and silently got every block. Each dropped empty is now
    recovered from the option count, and `::` is accepted so nothing has
    to depend on an empty argument surviving a shell.
    A second trap, caught by re-measuring python-pcl_skbuild's 68 headers
    through the real `run_config` path rather than trusting the fixture:
    the first cut dropped a block's interleaved cimports WITH the block,
    on the theory that they belonged to it. They do not — the emitter
    attaches `from libcpp.vector cimport vector` to whichever block is
    open when the include or first reference is seen — so five compat
    shims lost the `vector` / `string` / `shared_ptr` cimport their KEPT
    block needed and stopped compiling (68/68 became 63/68). Import lines
    are never filtered now; hoisting dedups and an unused cimport is
    harmless. The fixture's `c` block is the only user of `std::vector`
    for exactly this reason.
    Gating: `tests/input_options/namespaces.h` (a file-level declaration,
    `a`, nested `a::b`, `c`) generated four ways and checked by block
    count and content; on the Python side a TWO-BACKEND PARITY GATE runs
    the mini_pcl config through both backends and asserts every
    declaration the libclang path emits comes out of the cppast path too
    (the block-level vs per-function `nogil` spelling canonicalised).
    Measured on the pipeline through `generate_job_cppast` itself — the
    path a `--backend cppast` switch in its `generate.py` would take,
    `namespaces` filter applied: **68/68 compile**, 57/68 line-for-line
    in canonical form (4 exact, 53 modulo cimport order), 0 `# skipped:`.
    Nothing on this tool's side keeps that pipeline on libclang any more.

59. ~~#58 shipped with three defects~~ (pxd-reviewer):

    * **a dropped block LEAKED through a multi-line import expansion.**
      `#include <stdint.h>` becomes eight `from libc.stdint cimport ...`
      lines that are ONE entity string; only its first line carries the
      block indentation and the continuations sit at column 0. Inside a
      dropped block those hit the "any other top-level line ends the
      block" reset, `keep` came back on, and the rest of that block was
      emitted with no header above it — `Possible inconsistent
      indentation` from cython, exit 0 from the tool. A single-line
      `<vector>` include is indented and never triggered it, which is
      why the fixture passed; a mirror-header shape with `<stdint.h>`
      plus a file-level typedef reproduced it at once, and so did
      `--namespace zzz_nomatch` over the committed `c_api.h`. → import
      lines are excluded from the reset. The fixture now carries exactly
      that shape.
    * **`namespace = ::` in a CONFIG FILE matched nothing**, silently:
      the `::` → `""` normalisation ran before the config entries were
      appended. → moved after them.
    * **a `--namespace` that selects nothing was silent** on both
      backends — an empty pxd but for the hoisted cimports, exit 0. →
      the tool warns per unmatched name (`--namespace 'pcl' matched no
      extern block`), and the delegation backend's stderr scrape
      surfaces it in `GenerationResult.warnings`. (The Python filter
      stays quiet; parity there is a follow-up.)

    The two-backend parity gate also compared plain line SETS, which
    cannot see a declaration emitted in the wrong block. It now keys
    every line by its extern block. That is what made limitation 2e
    visible (closed by #60).

60. ~~A file-level declaration AFTER a namespace block landed inside
    that block~~ (limitation 2e, found by the reviewer probing #58). The
    file-level `cdef extern from "file":` header was written once, at
    file start, and never re-opened after a namespace exit, so
    `namespace a { ... } int after();` declared `after()` under
    `namespace "a"`: Cython linked it as `a::after`, `--namespace a` kept
    it in the wrong place and `--namespace ::` dropped it. → the header
    emitter now tracks whether the open block is the file-level one and
    re-opens it before the first file-level entity that follows a
    namespace block (what the Python emitter already did); a namespace
    re-opened after that gets its header again. `namespaces.h` carries
    both shapes, and the gate asserts the header standing above each
    trailing entity in every filtered run and the unfiltered one. None
    of python-pcl_skbuild's 68 mirror headers has this shape, so the
    committed pxd are unchanged.

    The Python filter's silence on a no-match `--namespace` (the parity
    follow-up #59 left) is closed in the same change: `parse_header`
    records every namespace that reached the filter and warns, in the
    C++ tool's exact wording, for each configured name it never saw.

61. ~~#60's Python warning shipped with two defects, and the C++ tool's
    notion of "matched" had a hole of its own~~ (pxd-reviewer probing
    #60):

    * the Python check keyed on namespaces that REACHED the filter, so a
      namespace holding only a `using namespace` directive or an alias
      counted as matched and the pxd came out empty, silently;
    * it ran BEFORE the macro pass, which can supply the file-level block
      by itself, so `--namespace ::` on `#define LIMIT 42` plus a
      namespace warned falsely while emitting that very block;
    * the C++ pass counted a header as matched when it was KEPT — but the
      file-start header is written unconditionally and a using-only
      namespace gets one too, both dropped as empty further down — so
      `--namespace ::` on a header with no file-level declaration was
      silent (pre-existing since #58).

    → "matched" now means a block with a body came out, on both sides:
    the Python check runs after the macro pass and keys on the blocks
    that hold entities; the C++ pass looks past blank and import lines
    for an indented body before counting a header. `namespaces_empty.h`
    (no file-level declaration, a using-only namespace) gates both, and
    the backend test runs it through both backends.

62. ~~Nested types inside a class came out wrong four ways~~ (pxd-reviewer
    probing #60, then widened by probing the shape):

    * `cdef struct In:` / `cdef cppclass Inner:` under a `cdef cppclass
      K:` — cython: `Expected an identifier, found 'cdef'`. The enum
      emitter knew to omit `cdef` inside a class; the record emitters
      never did, and the promotion pass (#49) stripped it only inside a
      struct it had just promoted. → every block header below the
      extern-block level drops `cdef`, in one pass.
    * a struct holding a nested type stayed `cdef struct`, whose body
      admits fields only. → it promotes to `cdef cppclass` like a struct
      with methods or member typedefs does.
    * `enum class Kind` was emitted as a plain `enum`, so its enumerators
      would be referenced unscoped and fail at C++ compile time — a
      silent one. → `cpp_enum::is_scoped()` keeps the `class`
      (`cdef enum class Top:` at block level, `enum class Kind:` nested;
      both accepted by cython 3.3, and the libclang emitter's spelling).
    * the ENCLOSING class's private members leaked after a nested struct:
      kind and access were two single flags, so `struct In {...};`
      inside `class K` turned K into "a struct" (public by default) for
      the rest of its body — `int hidden();` after it came out. A nested
      *class* did not leak but left its own last access state behind.
      → the pair is saved when a class/struct is entered and restored on
      its exit (the templated inner `class_t` is skipped with both
      events, so pushes and pops pair up).

    `nested_types.h` carries all four shapes plus a nested struct in a
    class template (`Box.Item first()` inside `cdef cppclass Box[T]`,
    `Box[int].Item` at a use site — both accepted), gated by content and
    by cython on the pxd AND a use-site pyx; the backend test asserts the
    same lines out of both backends. python-pcl_skbuild's 68 mirror
    headers have no nested type in a class (its RangeImage mirror hoists
    `CoordinateFrame` out), so the committed pxd are unchanged.

63. ~~Reserved names produced a pxd that lies~~ (probing ordinary C++
    names through both backends): `int pass;` came out as `int pass_`,
    which cython accepts and the C++ compiler rejects -- there is no
    `pass_`; methods, functions, enumerators and array fields
    (`void import()`, `enum { None }`, `float in[3]`) kept the reserved
    word, a syntax error. → declared under a suffixed name together with
    the C++ one: `int pass_ "pass"`. Cython qualifies a class member
    through its object but writes any other quoted name verbatim, so
    namespace-scope names and unscoped enumerators are spelled out
    (`int raise_ "demo::raise"(int x)`). It ignores a quoted name inside
    an `enum class`, and a template's enumerator has no one qualified
    name: those are skipped, as are types with a reserved name and
    whatever uses them. Cython's own words (`include`, `cdef`, `IF`, ...)
    count as reserved.

64. ~~Base classes were never emitted~~: `class B : public A` came out as
    `cdef cppclass B:`, with no comment about it, so an inherited member
    did not exist for the caller. → public bases go into the header
    (`cdef cppclass B(A):`, `W(V[int])`), a base this pxd does not know
    or that has a non-type template argument is a `# skipped: base class`
    comment, and a plain struct that has a derived class becomes a
    cppclass, because cython CRASHES on a `cdef struct` base (the
    libclang backend did emit bases, and ran into exactly that).

65. ~~An anonymous namespace gave `namespace "a::"`~~ and `namespace ""`,
    both broken C++. → its members are declared in the enclosing block,
    which is how C++ looks them up.

66. ~~Initializers survived on function-pointer fields and in nested
    records~~ (`int(* cb)(int)=nullptr`, `struct In: int v=1`). The scan
    stopped at the declarator's parenthesis, and a nested header, having
    lost its `cdef`, was not recognised as a record.

    `reserved_names.h`, `base_classes.h` and `anonymous_namespace.h` gate
    #63-#66; `tests/test_working_declarations.py` builds a wrapper on
    each with a C++ compiler, through both backends, and checks the values
    it returns, since cython alone passed `pass_`.

67. ~~Class syntax Cython does not know went into the pxd~~: `= 0`,
    `noexcept`, `volatile` and `&` after a parameter list, `mutable`,
    `class X final` (emitted as `cdef final X:`), `Ts... ts`. Worse, some
    of it was silent and wrong: the members of an explicit specialization
    were appended to the primary template, those of `struct {...} pos;` to
    the enclosing class, private static members and the `private:` part of
    a struct were exported, deleted constructors too, and a conversion
    operator vanished without a comment. → `isLeftOut` decides on the AST,
    before any text exists, and leaves a `# skipped:` line where there is
    something to report; `dropSignatureTail` keeps only `const`.
    `operator bool`, `T=*` for defaulted template parameters,
    `std::function` and array typedefs (`mat[2][3]` was a plain `int`) are
    declared; `std::array` and `char16_t` are skipped. A default argument
    containing a quote or brace no longer breaks the expansion.

68. ~~`typedef enum { A, B } Name;` disappeared~~ with libclang 18: it
    reports the enum under the typedef's name, cppast looks for that name
    behind `enum`, logs "unexpected tokens in enum name" and drops it --
    coverage.h's `Level` had been missing all along. And since typedef
    names were handed to unnamed blocks in order, the next `enum { K };`
    was called `Name`. → a name goes only to the block directly before its
    typedef. The enumerators were read from the header's text here until
    cppast itself was fixed (#76).

69. ~~A forward declaration hid the definition~~: `class B;` became an
    empty `cdef cppclass B:`, and to everything declared before the real
    one B had no members (`a.b.v`: "Object of type 'B' has no attribute").
    cython accepted the pxd. → `cdef cppclass B` without a body, with the
    definition's keyword. cython crashes on that for a template in use and
    has no such form for an enum, so those definitions move up to the
    forward declaration; where one needs a type declared in between, the
    lines that use it are skipped instead. (The libclang backend skipped
    every use of such a type, with a warning; it does the same as here
    now.)

    `modern_syntax.h` and `forward_decls.h` gate #67-#69.
70. ~~`typedef void cb(int);` came out as `ctypedef void(int cb)`~~: a
    typedef of a function, not of a pointer to one (event2/http.h, yaml.h),
    has no `(*` for the name to stand behind. Now `ctypedef void cb(int)`.
71. ~~`<sys/types.h>` became `from posix.sys.types cimport sys.types`~~:
    neither that nor any other cimport derived from a posix header's name
    exists. The names of posix.types are imported where they are used.
    Also: `template <typename>` is `[Unnamed0]` instead of `[]`; operators
    `&&`, `||`, `<=>`, `new`, `delete`, `co_await` and `""` are skipped.
72. ~~A public declaration that names a private type was emitted~~ (json's
    `map[Value.CZString, Value]`), and so was a typedef that hides one of
    a base class, which cython calls redeclared (pcl/point_representation.h).
    The first is skipped; the second is too, and its uses are written out:
    `shared_ptr[Derived[T]] makeShared()`.
73. ~~A forward declaration inside a class hid the definition~~, as #69 at
    file level: `cppclass const_iterator` without a body now. And a type
    called `object`, `api`, `packed`... is skipped: cython reads the word
    as something else where it expects a type (z3++.h).
74. ~~A qualified name resolved to any declaration with the same last
    name~~: `typename CloudT::Ptr` became the Ptr of the class at hand and
    `std::exception` the library's own `exception`, silently the wrong
    type. Now the qualifier has to be the namespace that declares it (or
    the name cimported). What uses a skipped typedef is skipped as well.
    `real_world.h` gates #70-#74. Not fixable here: cppast fails to parse
    `const DepthMap &DepthMap() const;` (a method named like the type it
    returns) and drops it, with an error on stderr.

75. ~~One type from another header made the whole pxd unusable~~: cython
    rejects a file for a single unknown name, and most real headers have
    one. → a last pass, `skipUndeclaredTypes`, looks every type name up in
    what the pxd declares, its scopes and base classes, and the cimports.
    What it cannot find becomes `# skipped: ... (uses X, which this pxd
    does not declare)`, and so does what uses a skipped typedef. Names of
    Cython's own modules (`vector`, `string`, `FILE`, `time_t`...) are
    cimported where they are used, whichever header the file includes.
76. ~~cppast crashed on some headers and never returned on others~~, all
    in cppast itself. It followed an `#include` inside `extern "C" {` or a
    namespace into the other file, which its tokenizer cannot read
    (string.h, lz4, zstd); `friend class X;` with X declared in another
    header is the same; the search for a declaration's `;` ran on for ever
    at the end of the file (pcl/geometry/boost.h). And it dropped every
    `typedef enum { ... } Name;` with libclang 18; #68 read those from the
    header's text, which fails where the enumerators come from a macro
    (brotli, hwloc.h). → `patches/cppast.patch`, applied once by CMake to
    the checkout in `CPPAST_DIR` or the one FetchContent makes. A patch
    that no longer fits is a warning, not an error.
77. ~~Nearly every PCL header failed in the preprocessor~~: cppast runs
    clang with `-CC`, which keeps the comments of macro bodies, and Boost's
    `#include BOOST_PP_STRINGIZE(...)` then names a file `x.hpp /**/`. →
    comments in macros are always removed; the flag for it is accepted and
    changes nothing. `--std` also takes `c++17` and `c++20`.
78. ~~Names ending in `const` were cut in two~~: `bool is_const()` became
    `bool is_ const()`. → a glued `<type>const` is split only when the
    header has no such name.
79. Smaller ones from the same sweep: `const` moved in front of `extern` or
    `ctypedef`; `volatile` is dropped, as in Python; `const char* = nullptr`
    kept its default; a file-level `static` function got `@staticmethod`;
    the fields of `typedef struct {...} *P;` landed in the namespace; types
    nested in a union; `Handler[float, 2]`; a base class nested in another
    (`Writer.Factory`); `class exception : public std::exception` as its own
    base, which crashes cython.

    `undeclared_types.h` gates #75-#79 for both backends
    (`tests/test_undeclared_types.py`).

    The sweep: 407 headers from /usr/include, 160 of them PCL 1.14's, each
    generated and compiled with cython. Before: 83 pass, 25 crashed, 9 never
    returned. Now 387 pass; the 19 that do not generate fail in the Python
    tool too (Qt headers that are not installed, for one), and `z3_api.h`
    is no valid C++. Declaring less is the other way to pass, so the names
    were compared with the Python tool's: about a tenth was skipped here
    that Python declares, which #80 brought down to 86 names of 15,000.

80. ~~A typedef from another header cost every declaration that used it~~:
    `uLong crc32(uLong, ...)` was skipped (#75) because the pxd has no
    uLong. → `foreign_types.hpp` parses the header once more with libclang,
    only when such a name turns up, follows each reference the header makes
    to a typedef, and `skipUndeclaredTypes` writes out what it stands for:
    numbers, pointers, `std::` templates Cython has (with the cimport), and
    classes of the header itself. `int64_t` and its like keep their name,
    being `long` on one platform and `long long` on another. A name that
    means two types in one header (`size_type` of two base classes) is
    skipped, not guessed. Also: `typedef enum {...} X;` in a namespace lost
    its name, `__restrict` is dropped as in Python, and `using Int =
    Json::Int;` in a class vanished without a comment.
    `foreign_types.h` gates it (`tests/test_foreign_types.py`, both
    backends). Left out still: function-pointer typedefs of another header,
    and typedefs of templates that are defined further down.

81. ~~`typedef struct {...} X;` could be declared but not used~~: `cdef
    struct X:` makes Cython write `struct X` into the C++, and there is no
    such struct; cython accepts it, the C++ compiler does not. Same for
    enums and unions, and in the Python implementation too. → `ctypedef
    struct X:`. libclang 18 reports such a struct under its typedef's name,
    so cppast has to look at the tokens (`patches/cppast.patch`); the
    Python side reads it off the USR. In a class nothing changes: Cython
    writes a nested name without the keyword.
    `typedef_named.h` gates it, compiled with the real header.

    Found by using every declaration of the sweep's pxds in generated code
    and compiling that with the real headers (15,000 declarations without
    templates). What g++ still rejects of the C++ tool's output (57)
    is mostly headers that do not stand alone; the wrong type among them is
    #82.

82. ~~`Derived::X`, where Derived redefines the base's typedef X, got the
    base's type~~ (GDAL's `OGRCompoundCurve::ChildType`): the pxd can only
    declare the base's X (#72), and only Derived's own members had theirs
    written out. → so have classes derived from it and `Derived.X` /
    `Derived[int].X` anywhere, with template arguments put in
    (`Redefined`); what cannot be written, a function pointer, is skipped.
    The Python implementation had it for `Derived::X` only, and dropped the
    inner const of `const T *const *` everywhere.
    `redefined_typedefs.h` gates it, compiled with the real header.
    Left: a method that differs from the base's in its return type only is
    "ambiguous" to cython at the call.

83. ~~Enumerators got wrong values~~: the last literal of an expression was
    printed as its value (`1 << 3` as 3, `6 - 1` as -1, `~0` as 0), and
    `1'000` was a syntax error. → only a lone literal, signed or
    parenthesized, is printed; without a value Cython uses the C++ name,
    which is always right. The Python implementation printed 0 for every
    enumerator of a class template, where libclang evaluates nothing; it
    now keeps the literals there too.
    `input_options/enum_values.h` gates it, in both.

84. ~~A namespace was removed from the middle of other names~~: in a
    namespace `n`, `In::Q` became `IQ` and `other::n::Y` became `otherY`,
    so the declarations using them were skipped. → `replaceQualifier`
    matches whole names only.
    `input_options/qualifier_boundaries.h` gates it.

85. ~~`typename In::Q`, `typename Outer<T>::In::Q` and
    `typename Vec<T>::Item` were skipped~~, in both implementations. → a
    class nested in the one at hand is written `In.Q`, without its outer
    class, and a type member of another template `Vec[T].Item`
    (`resolveTypename`). Only what the pxd declares: a private class is
    still skipped. So are `typename V::Item` for a typedef V, which
    Cython writes into the C++ as `V::Item`, and `typename Outer<T>::In::Q`
    outside Outer: Cython's grammar has no second level after `Outer[T]`.
    `dependent_names.h` gates it, compiled with the real header.


### Compilation-database mode (real PCL, verified on Linux)

`--database_dir <build> --database_file <a-TU-in-the-db>` feeds cppast the
exact flags of a CMake build (`-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`).
Verified against a real `find_package(PCL)` consumer: include dirs
(`-I/usr/include/pcl-1.14`, eigen) and the standard arrive from the
database and `pcl/PCLHeader.h` generates. Two caveats:

- **`--fast_preprocessing` is required for Boost-macro-heavy headers** —
  cppast's own preprocessing mangles `#include BOOST_PP_STRINGIZE(...)`
  (trailing `/**/` survives into the computed path) and errors out.
- ~~Known emission gaps on real-PCL constructs~~ — closed by #34-#37 above;
  the real `pcl/PCLHeader.h` (PCL 1.14, via `--fast_preprocessing`) now
  generates `[cython OK]`, matching the Python implementation's output.

## `.pyd` (Windows)

A `.pyd` is the *compiled* extension on Windows (the counterpart of the `.so`
shown in the demos), produced by the **same** Cython+setuptools build — not a
generator artifact. The example/scaffold `setup.py` now use a portable C++
standard flag (`/std:` on MSVC, `-std=` elsewhere) so the toolchain that emits
`.pyd` works. See [PYD.md](PYD.md).

86. ~~Arrays as parameters lost their const, or the pxd did not compile~~:
    `double angle(const double in[2])` came out as `double in[2]`, which no
    caller holding a `const double*` can use, with the parameter's name left
    a Python keyword; `const float (*v)[3]` as `float const(* v)[3]`, a
    syntax error; `typedef const double V3[3]` without its const; `double
    (*p)[2] = grid;` with its initializer. → the const of array elements
    moves west (`constBeforeArray`) instead of being dropped as a by-value
    parameter's, names are looked for in front of the dimensions, and the
    initializer pass steps over `(*p)[2]`.
    The Python implementation skipped every pointer or reference to an
    array, and function pointers that take an array or another function
    pointer; both are declarators Cython has. Still skipped by both: a
    function that RETURNS such a pointer (`const float (*rows())[4]`).

    `array_declarators.h` gates it, compiled with the real header. Found in
    PCL's `poisson4/factor.h` and VTK's `vtkUniforms.h`.

87. ~~A skipped static method left its `@staticmethod` behind~~, which made
    the NEXT method static (`R.size()` for `r.size()`), or ended the class
    with a syntax error. → it goes with the method (here in the iostream /
    qualified-name pass; the later passes did so already).

88. ~~A defaulted template parameter of a function was asked of every
    caller~~: `template <typename T, int N = 3> T times(T)` came out as
    `times[T, N]`, which no call can fill in; the Python implementation
    wrote `[T, N=*]`, which cython takes on a class only, for all of
    `pcl/common/point_tests.h`'s `enable_if` overloads. → trailing ones the
    signature does not use are left out in both. The Python implementation
    also declared static member templates without `@staticmethod`.

    `function_defaults.h` gates #87 and #88, compiled with the real header.

## Known remaining limitations

1. **Free operators over un-cimportable std types** — e.g.
   `operator<<(std::ostream&, …)` in draco's raw `status.h`. Cython ships no
   `libcpp.ostream`, so such a declaration cannot be expressed; these need
   manual editing or a curated cimport map. (This is the only failure left in
   the fetched `status.h`; the committed `statuslike.h` covering the rest of
   that header passes.)
1b. ~~Cross-header names do not resolve~~ — closed by #51's
   `--extra_cimport` / `--typemap` and #52's `--config`; the nine-header
   sweep is 8/9 with the options composed. types.h itself stays out of
   scope (template metaprogramming).
1c. ~~Member FUNCTION templates lose their parameter list~~ — fixed by
   #48; PCLPointCloud2's `at` now emits `T& at[T](...)` and its only
   remaining sweep failures are family 1b names (PCLHeader, uindex_t).
1d. ~~A `const` method on an UNPROMOTED `cdef struct` emits invalid text
   silently~~ — fixed by #49 (method-bearing structs promote).
2. **Move semantics** (`T&&`) emit but Cython only warns ("Rvalue-reference as
   function argument not supported") — harmless but noise.
2c. ~~Foreign-namespace qualifiers survive~~ — closed by #56; an
   unresolvable tail now skips with a reason instead of emitting `::`.
2d. **A function-pointer `ctypedef` loses its parameter NAMES** (the
   types are correct as of #57): `ctypedef void(*Fn)(shared_ptr[Widget],
   void*)` where the libclang emitter writes `(shared_ptr[Widget] w,
   void* user_data)`. Names in an extern declaration are documentation, so
   this is cosmetic.
2e. ~~A file-level declaration AFTER a namespace block lands inside that
    block~~ — fixed by #60; the file-level block is re-opened, on both
    backends identically.
2b. **No NAME filtering.** `--include-name` / `--exclude-name` have no
   counterpart flags here (namespace filtering does, since #58), so the
   Python `--backend cppast` path refuses them rather than degrading (as
   it does for `--no-macros`, `--compile-db`, `--pyx-scaffold` and C
   mode). python-pcl_skbuild's configs use none of them, and batch
   `--config` mode now drives this backend, so nothing on this list keeps
   that pipeline on libclang any more — only the choice to stay there.
3. **Real PCL/draco headers** need their full include tree on `-I` to parse
   (they `#include` siblings); the committed `templates.h` / `vectord.h` /
   `statuslike.h` fixtures exercise the same constructs self-containedly.

## How to reproduce

```sh
brew install llvm cmake ninja
./bootstrap.sh                 # build + run tests
# real libraries:
tests/fetch_libs.sh draco
INCLUDES="-I.deps/draco/src" ./run_tests.sh
```

## Assessment

Auto-generating `.pxd` from C/C++ with cppast is **feasible and demonstrated**
for C and non-templated C++. To make the output drop-in valid Cython (and to
cover PCL/draco), the work is entirely in the `.pxd` *emission* layer — chiefly
the formatting bugs above and template class/function support.
