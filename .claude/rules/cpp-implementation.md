---
paths: "cpp/**"
---
# C++ implementation rules (cpp/ — cppast_autopxd)

## Architecture

- `main.cpp` — CLI (cxxopts) + cppast `libclang_compile_config`.
- `autopxd.hpp` — visitor over the cppast AST plus a PIPELINE OF TEXT
  POST-PROCESS PASSES over the emitted lines (import hoisting, anonymous
  flattening, angle->square brackets, skip-comments, `pass` insertion...).
  New emission rules are added as passes in that chain, in the established
  style; order matters (flatten before `pass` insertion, etc.).
- `generator/` — token generator architecture consumed by `code_gen.hpp`.
- `nodes.h` — PxdNode tree the visitor builds.
- `foreign_types.hpp` — what the typedefs of included headers stand for,
  asked from libclang directly because cppast does not look there (#80).
- `patches/cppast.patch` — fixes to cppast itself, for a crash, a hang or
  an entity it drops (#76). `.deps/cppast` is gitignored, so a change made
  there is lost until it is in the patch: `git -C .deps/cppast diff >
  patches/cppast.patch`. CMake applies it to a clean checkout.

## The ledger

- `FEASIBILITY.md` numbers every emission fix (#1..#80 so far). When you
  fix or add a behavior, append a numbered entry with the before/after.

## Build & test

```sh
cd cpp && ./bootstrap.sh      # clones cppast into .deps/, builds, tests
bash run_tests.sh             # committed fixtures are gating; all must be
                              # [cython OK]
pip install ./cpp             # scikit-build + CMake packaging: builds the
                              # binary (FetchContent clones cppast when
                              # .deps/ is absent), ships it in the
                              # cppast_autopxd_native package with the
                              # `cppast-autopxd` console script
```

- LLVM discovery: Homebrew keg on macOS, `llvm-config`/`llvm-config-N` on
  Linux; override with `LLVM_PREFIX`. Never hard-code an LLVM path.
- Fixture policy: committed `tests/input/*.h` are gating; subdirectories
  (`tests/input/draco/` etc.) are fetched real-world samples and
  informational. New behaviors get a committed, self-contained fixture.

## Emitter modes

- `--extern_from` / `--except_plus` / `--no_nogil` are the counterparts of
  the Python emitter's `extern_from` / `except_plus` / `nogil`, and are
  what lets this tool serve python-pcl_skbuild's pipeline through the
  delegation backend. `extern_from` is also a config key, single-valued:
  a duplicate is a located error and the command-line flag wins.
- `except +` placement is compiler-proven, not guessed (#54):
  `except + nogil const` is the ONLY accepted spelling of a const method
  (`const except +`, `except + const` and `const nogil` are syntax
  errors), so under `--no_nogil` the const is dropped. A non-const `T&`
  return never takes `except +` — cython's try/catch stores a by-value
  temporary, so the caller would get a reference to a copy.
- Two traps the pass shape invites (#55): by this point templates are
  already `[...]`, so a `<` in a declaration is an OPERATOR NAME, never a
  bracket; and a `(` immediately followed by `*` is a function-pointer
  DECLARATOR, not a parameter list.
- Option values are taken verbatim: `CXXOPTS_VECTOR_DELIMITER` is disabled
  in `main.cpp` because cxxopts otherwise splits a repeatable option's
  value on commas, which silently broke `cimport A, B`. It also DROPS an
  empty argument outright, so any option where "" is meaningful needs a
  spelled form (`--namespace ::` for the global block) and the dropped
  count recovered from `options.count()` (#58).
- `--namespace` is an EXACT match on the block's full name, like the
  Python filter: `pcl` does not cover `pcl::io`. It runs before import
  hoisting; IMPORT LINES ARE NEVER DROPPED (the emitter attaches them to
  whichever block is open, not the one that needs them) and never end a
  block either (a multi-symbol include expansion has column-0
  continuation lines). A name that matches nothing warns (#58, #59), and
  "matched" means a block with a BODY came out (#61): the file-start
  header is written unconditionally and a using-only namespace gets one
  too, both dropped later as empty, so a kept header alone is no match.
- The file-level extern block is written once at file start and RE-OPENED
  before the first file-level entity that follows a namespace block (#60);
  a namespace re-opened after that gets its header again. Consecutive
  same-name blocks are never merged (neither backend does), and a
  re-opened file-level header has an empty block namespace like the
  first, so `--namespace ::` keeps both.

## Nested types and class state (#62)

- Every block header BELOW the extern-block level drops `cdef` (`struct
  In:`, `enum class Kind:`, `cppclass Inner:`), in one late pass — never
  rely on an individual emitter to know it is nested.
- A struct promotes to `cdef cppclass` when it holds a method, a member
  typedef, template parameters, OR a nested type: a `cdef struct` body
  admits fields only.
- A scoped enum keeps its `class`; as a plain `enum` the enumerators
  would be referenced unscoped and fail at C++ compile time, silently.
- `isClass` / `isClassAccessPublic` describe the class being emitted; a
  nested class/struct saves the enclosing pair on entry and restores it
  on exit (`classCtxStack`). A single flag here leaked private members.

## Name and spelling rules (#56)

- A QUALIFIED name from another namespace resolves to its bare tail when
  that tail is cimported, or declared in the file under that very
  namespace (#74: `typename Cloud::Ptr` is not this class's Ptr) — Cython has no
  qualification for a cimported name, so the cimport IS the statement of
  what the bare name means. An unknown tail is never guessed: the
  declaration becomes a `# skipped:` comment naming the reason.
- A variable's `const` is not a by-value parameter's. libclang prints both
  as `T const name`; dropping it is right in a parameter list and wrong
  outside one, where `const bool X = true;` became the assignable
  `bool X=true`. Variables get const moved west, initializers cut, and
  `constexpr` turned into `const` (`namespace_constants.h` gates it).
  Cython only WARNS about a leaked int initializer, so check content.
- Never search for `const` (or any keyword) as a bare SUBSTRING.
  `reconstruct`, `constant_value` and `const_pointer` were all corrupted
  that way. `const<letter>` is unsplittable in principle — it cannot be
  told from those names — so only `<type>const` is split.
- A pxd cannot carry a default argument at all (`=*` is rejected inside
  `cdef extern`; it is only for template parameter defaults), so C++
  defaults expand into one declaration per callable arity.
- Parameter names are documentation, but cython still parses them: a
  Python keyword (`in`) gets a `_` suffix. For any OTHER name the suffix
  alone is a lie cython cannot see: it needs the C++ name as well,
  `int in_ "in"` (#63). `declareReservedNamesAndBases` does that, and
  writes the base classes (#64); it runs last because no earlier pass can
  read what it writes.
- Resolution needs a leading qualifier NAME. After the angle->square pass a
  dependent name reads `vector[int]::iterator`; there is nothing to strip,
  so it skips. And a name the emitter GLUED (`shared_ptrpcl::X`) must be
  fixed where it is glued, never resolved — resolving it yields a pxd
  cython accepts and the C++ compiler rejects (#57).

## Skip discipline

- What a pxd does not declare is decided on the AST, in `isLeftOut`, not by
  matching emitted text: private members and deleted functions leave
  silently, everything else with a `# skipped:` line (#67). A `false`
  there for a container means its children are not visited either.
- cppast can drop an entity it fails to parse and still exit 0 (`[libclang
  parser] [error]` on stderr): check that log when something is missing
  from a pxd (#68).
- A declaration Cython cannot express becomes a `# skipped: <decl> (<why>)`
  comment — the rest of the file must stay `[cython OK]`.
