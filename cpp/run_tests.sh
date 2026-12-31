#!/usr/bin/env bash
# run_tests.sh - generate .pxd for every header under tests/input and report.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOOL="$ROOT/cppast_autopxd"
[[ -x "$TOOL" ]] || TOOL="$ROOT/cppast_autopxd.exe"   # Windows build output
OUT="$ROOT/tests/output"
STD="${STD:-c++14}"

[[ -x "$TOOL" ]] || { echo "build the tool first: ./bootstrap.sh" >&2; exit 1; }
mkdir -p "$OUT"
# Optional extra include roots, e.g. INCLUDES="-I/path -I/path2" for draco/PCL.
# Build the array guardedly (macOS' bash 3.2 + `set -u` treats an empty
# "${arr[@]}" as an unbound variable).
EXTRA_INC=()
if [[ -n "${INCLUDES:-}" ]]; then
  read -r -a EXTRA_INC <<< "${INCLUDES}"
fi

# Optional: validate the generated .pxd actually parses as Cython. Enabled when
# a `cython` binary is found, or one is pointed to via CYTHON=/path/to/cython.
# (Set CYTHON=skip to disable.) Validation compiles a tiny `cimport <name>`.
CYTHON="${CYTHON:-$(command -v cython || true)}"
cython_check() {
  [[ -n "$CYTHON" && "$CYTHON" != "skip" && -x "$CYTHON" ]] || return 2  # 2 = unavailable
  local name="$1" pxd="$2" tmp
  tmp="$(mktemp -d)"
  cp "$pxd" "$tmp/$name.pxd"
  printf 'cimport %s\n' "$name" > "$tmp/use_$name.pyx"
  ( cd "$tmp" && "$CYTHON" --cplus "use_$name.pyx" ) >"$tmp/err" 2>&1
  local rc=$?
  [[ $rc -ne 0 ]] && cp "$tmp/err" "$OUT/$name.cython.log"
  rm -rf "$tmp"
  return $rc
}

shopt -s nullglob
status=0
for hdr in "$ROOT"/tests/input/*.h "$ROOT"/tests/input/**/*.h; do
  name="$(basename "$hdr" .h)"
  log="$OUT/$name.log"
  # Committed fixtures live directly in tests/input/*.h and are part of the
  # pass/fail contract. Headers in subdirectories (tests/input/draco/, pcl/)
  # are third-party, fetched, gitignored real-world samples: still generated and
  # cython-checked, but their failures are informational (don't fail the run).
  case "$hdr" in
    "$ROOT"/tests/input/*/*) gating=0 ;;
    *) gating=1 ;;
  esac
  if "$TOOL" --output_dir "$OUT" --xml_dir "" --std "$STD" ${EXTRA_INC[@]+"${EXTRA_INC[@]}"} "$hdr" >"$log" 2>&1; then
    pxd="$OUT/$name.pxd"
    bytes=$( [[ -f "$pxd" ]] && wc -c <"$pxd" | tr -d ' ' || echo 0 )
    cbs=$(grep -c is_new_entity "$log" 2>/dev/null || echo 0)
    if [[ "${bytes:-0}" -gt 0 ]]; then
      cython_check "$name" "$pxd"; cy=$?
      case $cy in
        0) cytag="  [cython OK]" ;;
        2) cytag="" ;;  # cython unavailable
        *) cytag="  [cython FAIL -> $OUT/$name.cython.log]"; [[ $gating -eq 1 ]] && status=1 ;;
      esac
      printf 'OK    %-28s %5s bytes  (%s AST visits)%s\n' "$name" "$bytes" "$cbs" "$cytag"
    else
      printf 'EMPTY %-28s  (no entities; see %s)\n' "$name" "$log"; [[ $gating -eq 1 ]] && status=1
    fi
  else
    printf 'FAIL  %-28s  (tool exit!=0; see %s)\n' "$name" "$log"; [[ $gating -eq 1 ]] && status=1
  fi
done

# --- options block (gating): --extra_cimport / --typemap composition -------
# cross_base.h generates plainly; cross_ref.h needs Vec3 cimported from that
# pxd and the sibling-header alias myindex_t substituted away — the same
# shape as PCL's message headers (PCLHeader/uindex_t). The pair must
# compile together under cython.
OPT_IN="$ROOT/tests/input_options"
if [[ -d "$OPT_IN" ]]; then
  name="options"
  if "$TOOL" --output_dir "$OUT" --xml_dir "" --std "$STD" "$OPT_IN/cross_base.h" >"$OUT/cross_base.log" 2>&1 \
     && "$TOOL" --output_dir "$OUT" --xml_dir "" --std "$STD" \
          --extra_cimport "from cross_base cimport Vec3, Vec3Alias" \
          --config "$ROOT/tests/configs/cross_ref.conf" \
          "$OPT_IN/cross_ref.h" >"$OUT/cross_ref.log" 2>&1; then
    # A MULTI-SYMBOL cimport must survive as ONE line. cxxopts splits a
    # vector option's value on commas by default, which turned this into two
    # entries and wrote the second to the pxd as a stray indented line --
    # invalid Cython with exit 0. It is the form python-pcl_skbuild's config
    # uses, so keep a fixture on it.
    if ! grep -q '^from cross_base cimport Vec3, Vec3Alias$' "$OUT/cross_ref.pxd"; then
      printf 'NG    %-24s multi-symbol --extra_cimport was split\n' "$name"
      status=1
    fi
    if [[ -n "$CYTHON" && "$CYTHON" != "skip" && -x "$CYTHON" ]]; then
      # same availability guard as cython_check: without a cython binary the
      # generation-only gate must stay green, not fail on this block.
      tmp="$(mktemp -d)"
      cp "$OUT/cross_base.pxd" "$OUT/cross_ref.pxd" "$tmp/"
      printf 'cimport cross_ref\n' > "$tmp/use_cross.pyx"
      if ( cd "$tmp" && "$CYTHON" --cplus use_cross.pyx ) >"$tmp/err" 2>&1; then
        printf 'OK    %-24s cross-cimport pair  [cython OK]\n' "$name"
      else
        cp "$tmp/err" "$OUT/$name.cython.log"
        printf 'NG    %-24s [cython FAIL -> %s]\n' "$name" "$OUT/$name.cython.log"
        status=1
      fi
      rm -rf "$tmp"
    else
      printf 'OK    %-24s cross-cimport pair  [cython skipped]\n' "$name"
    fi
  else
    printf 'NG    %-24s generation failed\n' "$name"
    status=1
  fi
fi

# --- namespace-scope constants (gating): `const` kept, initializer gone ----
# By content: `int A=1` cython-compiles with only a warning, so a lost const
# and a leaked initializer both hid until a bool constant (`=true`) failed.
if [[ -f "$ROOT/tests/input_options/namespace_constants.h" ]]; then
  name="namespace_constants"
  if "$TOOL" --output_dir "$OUT" --xml_dir "" --std "$STD" \
        "$ROOT/tests/input_options/$name.h" >"$OUT/$name.log" 2>&1; then
    p="$OUT/$name.pxd"; bad=""
    while IFS= read -r want; do
      grep -qxF "$want" "$p" || bad="$bad [missing:$want]"
    done <<'EOWANT'
    const int FILE_CONST
    const bool FLAG
    const unsigned int BITS
    const double RATIO
    const int computed
    const char* const NAME
    const char* greeting
    const int TABLE[2]
    const unsigned int BRACED
    const int EXTERNAL
    int counter
        LOW = 1
        int size
        const int LIMIT
    int by_value(int amount) nogil
    int twice(int v) nogil
EOWANT
    grep -q 'constexpr' "$p" && bad="$bad constexpr"
    if [[ -z "$bad" ]]; then
      cython_check "$name" "$p"
      case $? in
        0) printf 'OK    %-24s const kept, initializers gone  [cython OK]\n' "$name" ;;
        2) printf 'OK    %-24s const kept, initializers gone  [cython skipped]\n' "$name" ;;
        *) printf 'NG    %-24s [cython FAIL -> %s]\n' "$name" "$OUT/$name.cython.log"; status=1 ;;
      esac
    else
      printf 'NG    %-24s%s\n' "$name" "$bad"; status=1
    fi
  else
    printf 'NG    %-24s generation failed\n' "$name"; status=1
  fi
fi

# --- emitter-mode block (gating): --extern_from / --except_plus / --no_nogil
# The flags that let this tool stand in for the Python implementation in
# python-pcl_skbuild's pxdgen pipeline. Generated twice from one fixture
# (with and without nogil) because the `except +` placement rules differ:
# `except + nogil const` is the only spelling cython accepts for a const
# method, and with --no_nogil there is no separator so the const is dropped.
# Checked by content, not just by exit code — an `except +` silently not
# emitted would still cython-compile.
if [[ -f "$ROOT/tests/input_options/emit_modes.h" ]]; then
  name="emit_modes"
  MODE_A="$OUT/emit_modes_nogil"; MODE_B="$OUT/emit_modes_no_nogil"
  mkdir -p "$MODE_A" "$MODE_B"
  # MODE_A takes extern_from from a CONFIG FILE and MODE_B from the flag, so
  # both routes to the same setting are covered.
  if "$TOOL" --output_dir "$MODE_A" --xml_dir "" --std "$STD" \
        --config "$ROOT/tests/configs/emit_modes.conf" --except_plus \
        "$ROOT/tests/input_options/emit_modes.h" >"$MODE_A/gen.log" 2>&1 \
     && "$TOOL" --output_dir "$MODE_B" --xml_dir "" --std "$STD" \
        --extern_from "demo/store.hpp" --except_plus --no_nogil \
        "$ROOT/tests/input_options/emit_modes.h" >"$MODE_B/gen.log" 2>&1; then
    a="$MODE_A/emit_modes.pxd"; b="$MODE_B/emit_modes.pxd"
    bad=""
    # --extern_from replaces the parsed file's name in both modes
    grep -q 'cdef extern from "demo/store.hpp"' "$a" || bad="$bad extern_from(nogil)"
    grep -q 'cdef extern from "demo/store.hpp"' "$b" || bad="$bad extern_from(no_nogil)"
    # const method: the one accepted order, and const dropped without nogil
    grep -q 'size_t size() except + nogil const$' "$a" || bad="$bad const-order"
    grep -q 'size_t size() except +$' "$b" || bad="$bad const-dropped"
    # mutable-reference returns stay exempt in both modes
    grep -q 'Value& at(size_t i) nogil$' "$a" || bad="$bad mutable-ref(nogil)"
    grep -q 'Value& at(size_t i)$' "$b" || bad="$bad mutable-ref(no_nogil)"
    grep -q 'Value& operator\[\](size_t i) nogil$' "$a" || bad="$bad mutable-ref-op"
    grep -q 'T& get\[T\](size_t i) nogil$' "$a" || bad="$bad mutable-ref-template"
    # a const-reference return is by-value safe, so it DOES take except +
    grep -q 'const Value& peek() except + nogil const$' "$a" || bad="$bad const-ref-return"
    # constructors, operator() and free functions take it too
    grep -q 'Store() except +$' "$a" || bad="$bad ctor"
    grep -q 'int operator()(int a) except + nogil$' "$a" || bad="$bad call-operator"
    grep -q 'size_t total(const Store& s) except + nogil$' "$a" || bad="$bad free-function"
    # `<` in an operator NAME is not an open angle bracket (every template
    # `<...>` is already `[...]` by this pass): operator< and operator<= must
    # not silently miss the `except +` their neighbours get.
    grep -q 'bool operator<(const Store& rhs) except + nogil const$' "$a" || bad="$bad operator-lt"
    grep -q 'bool operator<=(const Store& rhs) except + nogil const$' "$a" || bad="$bad operator-le"
    grep -q 'bool operator>=(const Store& rhs) except + nogil const$' "$a" || bad="$bad operator-ge"
    # `operator` must start a token: myoperator() is an ordinary function
    grep -q 'void myoperator(int a) except + nogil$' "$a" || bad="$bad name-ending-in-operator"
    # a function-pointer FIELD is not a callable declaration
    grep -q 'int(\* on_change)(int, int)$' "$a" || bad="$bad function-pointer-field"
    # --no_nogil really removes it (no bare `nogil` anywhere)
    grep -q ' nogil' "$b" && bad="$bad no_nogil-leak"
    if [[ -n "$bad" ]]; then
      printf 'NG    %-24s unexpected emission:%s\n' "$name" "$bad"
      status=1
    elif [[ -n "$CYTHON" && "$CYTHON" != "skip" && -x "$CYTHON" ]]; then
      # same availability guard as cython_check
      ok=1
      for d in "$MODE_A" "$MODE_B"; do
        ( cd "$d" && "$CYTHON" --cplus emit_modes.pxd ) >"$d/cython.log" 2>&1 || ok=0
      done
      if [[ $ok -eq 1 ]]; then
        printf 'OK    %-24s both emitter modes  [cython OK]\n' "$name"
      else
        printf 'NG    %-24s [cython FAIL -> %s]\n' "$name" "$MODE_A/cython.log"
        status=1
      fi
    else
      printf 'OK    %-24s both emitter modes  [cython skipped]\n' "$name"
    fi
  else
    printf 'NG    %-24s generation failed\n' "$name"
    status=1
  fi

  # extern_from is single-valued: a second one must be a LOCATED error, not
  # a silent last-one-wins. (The repeatable keys have no such rule.)
  dup="$OUT/emit_modes_dup.conf"
  printf 'extern_from = a/one.h\nextern_from = b/two.h\n' > "$dup"
  if "$TOOL" --output_dir "$MODE_A" --xml_dir "" --std "$STD" \
        --config "$dup" "$ROOT/tests/input_options/emit_modes.h" \
        >"$OUT/emit_modes_dup.log" 2>&1; then
    printf 'NG    %-24s duplicate extern_from accepted silently\n' "emit_modes"
    status=1
  elif ! grep -q 'more than once' "$OUT/emit_modes_dup.log"; then
    printf 'NG    %-24s duplicate extern_from failed without saying why\n' "emit_modes"
    status=1
  fi

  # Precedence: unlike the repeatable keys (which APPEND), a config
  # extern_from must LOSE to the flag — a command line silently overridden
  # by a file is the same class of bug as a silently ignored rule.
  prec="$OUT/emit_modes_prec.conf"
  printf 'extern_from = from/config.h\n' > "$prec"
  if "$TOOL" --output_dir "$MODE_A" --xml_dir "" --std "$STD" \
        --config "$prec" --extern_from "from/flag.h" \
        "$ROOT/tests/input_options/emit_modes.h" \
        >"$OUT/emit_modes_prec.log" 2>&1 \
     && grep -q 'cdef extern from "from/flag.h"' "$MODE_A/emit_modes.pxd"; then
    :
  else
    printf 'NG    %-24s --extern_from did not win over the config key\n' "emit_modes"
    status=1
  fi
else
  printf 'NG    %-24s tests/input_options/emit_modes.h missing\n' "emit_modes"
  status=1
fi

# --- name-resolution block (gating): the rules that decide whether the
# generated pxd is usable at all (#56). One fixture, one config, checked by
# content and then by cython with a stand-in sibling pxd on the path.
if [[ -f "$ROOT/tests/input_options/name_resolution.h" ]]; then
  name="name_resolution"
  NR="$OUT/name_resolution"; mkdir -p "$NR"
  if "$TOOL" --output_dir "$NR" --xml_dir "" --std "$STD" \
        -I "$ROOT/tests/input_options" --except_plus \
        --config "$ROOT/tests/configs/name_resolution.conf" \
        "$ROOT/tests/input_options/name_resolution.h" >"$NR/gen.log" 2>&1; then
    f="$NR/name_resolution.pxd"; bad=""
    # an identifier that merely CONTAINS "const" must survive intact
    grep -q 'void reconstruct(int\* out) except + nogil$' "$f" || bad="$bad reconstruct"
    grep -q 'int constant_value() except + nogil const$' "$f" || bad="$bad constant_value"
    grep -q 'const int\* const_pointer() except + nogil const$' "$f" || bad="$bad const_pointer"
    # a qualified name from another namespace resolves when cimported...
    grep -q 'void useWidget(const Widget& w) except + nogil$' "$f" || bad="$bad resolve-cimported"
    grep -q 'other::Widget' "$f" && bad="$bad unresolved-Widget"
    # ...and is SKIPPED WITH A REASON when it is not (never silent)
    grep -q '# skipped: void useGadget(const other::Gadget& g).*does not resolve' "$f" \
      || bad="$bad skip-unresolvable"
    # a Python keyword used as a parameter name is suffixed
    grep -q 'void copyInto(const Widget& in_, Widget& out) except + nogil$' "$f" || bad="$bad keyword-param"
    # C++ default arguments expand into one declaration per arity
    grep -q 'int saveWidget(const Widget& w) except + nogil$' "$f" || bad="$bad default-arity-1"
    grep -q 'int saveWidget(const Widget& w, bool binary) except + nogil$' "$f" || bad="$bad default-arity-2"
    grep -q 'int saveWidget(const Widget& w, bool binary, size_t precision) except + nogil$' "$f" \
      || bad="$bad default-arity-3"
    grep -q '=false\|= false\|=8\|= 8' "$f" && bad="$bad default-value-leaked"
    # a `::` that appears ONLY in a default value must not kill the
    # declaration: the default text is deleted before anything judges it
    grep -q 'void setLimits(Widget& w) except + nogil$' "$f" || bad="$bad default-only-qualifier"
    grep -q 'void setLimits(Widget& w, float lo, float hi) except + nogil$' "$f" \
      || bad="$bad default-only-qualifier-full"
    # a function-pointer typedef keeps its parameter TYPES: dropping the
    # template brackets glued the argument onto the name, and the resolution
    # pass then turned that into a silently WRONG type
    grep -q 'ctypedef void(\*WidgetCb)(shared_ptr\[Widget\], void\*)$' "$f" \
      || bad="$bad fnptr-template-arg"
    # a dependent name has no qualifier NAME before the `::`; resolving would
    # glue the tail onto the previous token, so it must skip instead
    grep -q '# skipped: vector\[int\]::iterator firstOf' "$f" || bad="$bad dependent-name"
    # ctypedef / using / union bind usable names, so a local reference to them
    # resolves rather than being reported unresolvable
    grep -q 'void useIndex(Index i) except + nogil$' "$f" || bad="$bad harvest-ctypedef"
    grep -q 'void useScalar(Scalar s) except + nogil$' "$f" || bad="$bad harvest-using"
    grep -q 'void useCell(const Cell& c) except + nogil$' "$f" || bad="$bad harvest-union"
    # a DATA MEMBER named with a Python keyword is declared with its C++ name
    grep -q '^        int in_ "in"$' "$f" || bad="$bad keyword-field"
    grep -q '^        float lambda_ "lambda"$' "$f" || bad="$bad keyword-field-lambda"
    if [[ -n "$bad" ]]; then
      printf 'NG    %-24s unexpected emission:%s\n' "$name" "$bad"; status=1
    elif [[ -n "$CYTHON" && "$CYTHON" != "skip" && -x "$CYTHON" ]]; then
      # same availability guard as cython_check
      printf 'cdef struct Widget:\n    int id\n' > "$NR/other_types.pxd"
      if ( cd "$NR" && "$CYTHON" --cplus name_resolution.pxd ) >"$NR/cython.log" 2>&1; then
        printf 'OK    %-24s resolve/skip/keyword/defaults  [cython OK]\n' "$name"
      else
        printf 'NG    %-24s [cython FAIL -> %s]\n' "$name" "$NR/cython.log"; status=1
      fi
    else
      printf 'OK    %-24s resolve/skip/keyword/defaults  [cython skipped]\n' "$name"
    fi
  else
    printf 'NG    %-24s generation failed\n' "$name"; status=1
  fi
else
  printf 'NG    %-24s tests/input_options/name_resolution.h missing\n' "name_resolution"
  status=1
fi

# --- namespace block (gating): --namespace, exact-match (#58) ------------
# One fixture with a file-level declaration, `a`, nested `a::b` and `c`.
# Checked by content: "a" must keep exactly the `a` block (not `a::b`, not
# the file-level one), `::` must keep exactly the file-level block, and the
# config-key route must agree with the flag.
if [[ -f "$ROOT/tests/input_options/namespaces.h" ]]; then
  name="namespaces"
  NS="$OUT/namespaces"; mkdir -p "$NS/a" "$NS/global" "$NS/conf" "$NS/c" "$NS/nomatch" "$NS/confglobal" "$NS/all"
  NE="$ROOT/tests/input_options/namespaces_empty.h"; mkdir -p "$NS/e_global" "$NS/e_using" "$NS/e_only"
  printf 'namespace = a\nnamespace = c\n' > "$NS/ac.conf"
  printf 'namespace = ::\n' > "$NS/global.conf"
  if "$TOOL" --output_dir "$NS/a" --xml_dir "" --std "$STD" --namespace a \
        "$ROOT/tests/input_options/namespaces.h" >"$NS/a.log" 2>&1 \
     && "$TOOL" --output_dir "$NS/c" --xml_dir "" --std "$STD" --namespace c \
        "$ROOT/tests/input_options/namespaces.h" >"$NS/c.log" 2>&1 \
     && "$TOOL" --output_dir "$NS/global" --xml_dir "" --std "$STD" --namespace :: \
        "$ROOT/tests/input_options/namespaces.h" >"$NS/global.log" 2>&1 \
     && "$TOOL" --output_dir "$NS/conf" --xml_dir "" --std "$STD" --config "$NS/ac.conf" \
        "$ROOT/tests/input_options/namespaces.h" >"$NS/conf.log" 2>&1 \
     && "$TOOL" --output_dir "$NS/confglobal" --xml_dir "" --std "$STD" --config "$NS/global.conf" \
        "$ROOT/tests/input_options/namespaces.h" >"$NS/confglobal.log" 2>&1 \
     && "$TOOL" --output_dir "$NS/nomatch" --xml_dir "" --std "$STD" --namespace zzz \
        "$ROOT/tests/input_options/namespaces.h" >"$NS/nomatch.log" 2>&1 \
     && "$TOOL" --output_dir "$NS/all" --xml_dir "" --std "$STD" \
        "$ROOT/tests/input_options/namespaces.h" >"$NS/all.log" 2>&1 \
     && "$TOOL" --output_dir "$NS/e_global" --xml_dir "" --std "$STD" --namespace :: \
        "$NE" >"$NS/e_global.log" 2>&1 \
     && "$TOOL" --output_dir "$NS/e_using" --xml_dir "" --std "$STD" --namespace only_using \
        "$NE" >"$NS/e_using.log" 2>&1 \
     && "$TOOL" --output_dir "$NS/e_only" --xml_dir "" --std "$STD" --namespace only \
        "$NE" >"$NS/e_only.log" 2>&1; then
    a="$NS/a/namespaces.pxd"; g="$NS/global/namespaces.pxd"; c="$NS/conf/namespaces.pxd"
    bad=""
    # `a` is opened twice (once more after the trailing file-level block)
    [[ "$(grep -c '^cdef extern from' "$a")" == 2 ]] || bad="$bad a-block-count"
    grep -q 'namespace "a":$' "$a" || bad="$bad a-kept"
    grep -q 'int outer_late(const Outer& o) nogil$' "$a" || bad="$bad a-late-kept"
    grep -q 'namespace "a::b"' "$a" && bad="$bad a-nested-leaked"
    grep -q 'int global_count' "$a" && bad="$bad a-global-leaked"
    grep -q 'trailing_count\|Trailing' "$a" && bad="$bad a-trailing-leaked"
    # the file-level block is opened twice: at file start and again after `c`
    [[ "$(grep -c '^cdef extern from' "$g")" == 2 ]] || bad="$bad global-block-count"
    grep -q 'int global_count() nogil$' "$g" || bad="$bad global-kept"
    grep -q 'int trailing_count() nogil$' "$g" || bad="$bad global-trailing-kept"
    grep -q 'cdef struct Trailing:$' "$g" || bad="$bad global-trailing-struct-kept"
    grep -q 'namespace "' "$g" && bad="$bad global-namespaced-leaked"
    grep -q 'outer_late' "$g" && bad="$bad global-late-leaked"
    [[ "$(grep -c '^cdef extern from' "$c")" == 3 ]] || bad="$bad conf-block-count"
    grep -q 'namespace "a":$' "$c" && grep -q 'namespace "c":$' "$c" || bad="$bad conf-a-c"
    grep -q 'namespace "a::b"' "$c" && bad="$bad conf-nested-leaked"
    grep -q 'trailing_count' "$c" && bad="$bad conf-trailing-leaked"
    # an IMPORT line is never dropped with a block: `c` uses vector, and the
    # emitter interleaved that cimport with an earlier (dropped) block
    cc="$NS/c/namespaces.pxd"
    grep -q '^from libcpp.vector cimport vector$' "$cc" || bad="$bad c-lost-cimport"
    grep -q 'vector\[int\] other_ids(const Other& o) nogil$' "$cc" || bad="$bad c-kept"
    [[ "$(grep -c '^cdef extern from' "$cc")" == 1 ]] || bad="$bad c-block-count"
    # #60 (limitation 2e): the file-level `trailing_count()` right after the
    # `c` block used to be emitted INSIDE it, i.e. linked as c::trailing_count
    grep -q 'trailing_count\|Trailing' "$cc" && bad="$bad c-trailing-leaked"
    # a dropped block must not LEAK through a multi-line import expansion:
    # <stdint.h> expands to eight cimport lines whose continuations sit at
    # column 0; the file-level typedef right after them must not reappear
    # headerless in an `a`-only pxd
    grep -q 'ctypedef' "$a" && bad="$bad a-dropped-block-leaked"
    grep -q 'index_t' "$a" && bad="$bad a-dropped-typedef-leaked"
    grep -q '^from libc.stdint cimport uint32_t$' "$a" || bad="$bad a-import-lost"
    # `namespace = ::` in a CONFIG means the file-level block too
    cg="$NS/confglobal/namespaces.pxd"
    [[ "$(grep -c '^cdef extern from' "$cg")" == 2 ]] || bad="$bad confglobal-block-count"
    grep -q 'ctypedef uint32_t index_t$' "$cg" || bad="$bad confglobal-kept"
    grep -q 'int trailing_count() nogil$' "$cg" || bad="$bad confglobal-trailing-kept"
    # unfiltered: six blocks (file, a, a::b, c, file again, a again), and the
    # header standing above each trailing entity is the right one
    al="$NS/all/namespaces.pxd"
    [[ "$(grep -c '^cdef extern from' "$al")" == 6 ]] || bad="$bad all-block-count"
    [[ "$(awk '/^cdef extern from/{h=$0} /int trailing_count\(\)/{print h}' "$al")" == "cdef extern from \"namespaces.h\":" ]] \
      || bad="$bad all-trailing-block"
    [[ "$(awk '/^cdef extern from/{h=$0} /cdef struct Trailing:/{print h}' "$al")" == "cdef extern from \"namespaces.h\":" ]] \
      || bad="$bad all-trailing-struct-block"
    [[ "$(awk '/^cdef extern from/{h=$0} /int outer_late\(/{print h}' "$al")" == "cdef extern from \"namespaces.h\" namespace \"a\":" ]] \
      || bad="$bad all-late-block"
    # a --namespace that selects nothing is never silent
    grep -q "warning: --namespace 'zzz' matched no extern block" "$NS/nomatch.log" \
      || bad="$bad nomatch-silent"
    grep -q '^cdef extern from' "$NS/nomatch/namespaces.pxd" && bad="$bad nomatch-emitted-block"
    # #61: "matched" means a block with a body came out. The file-start
    # header is always written and a using-only namespace gets one too;
    # both are dropped as empty, so neither may count as a match
    grep -q "warning: --namespace '::' matched no extern block" "$NS/e_global.log" || bad="$bad e-global-silent"
    grep -q '^cdef extern from' "$NS/e_global/namespaces_empty.pxd" && bad="$bad e-global-emitted-block"
    grep -q "warning: --namespace 'only_using' matched no extern block" "$NS/e_using.log" || bad="$bad e-using-silent"
    grep -q '^cdef extern from' "$NS/e_using/namespaces_empty.pxd" && bad="$bad e-using-emitted-block"
    grep -q "matched no extern block" "$NS/e_only.log" && bad="$bad e-only-false-warning"
    grep -q 'int f() nogil$' "$NS/e_only/namespaces_empty.pxd" || bad="$bad e-only-kept"
    if [[ -n "$bad" ]]; then
      printf 'NG    %-24s unexpected emission:%s\n' "$name" "$bad"; status=1
    elif [[ -n "$CYTHON" && "$CYTHON" != "skip" && -x "$CYTHON" ]]; then
      ok=1
      for d in "$NS/a" "$NS/global" "$NS/conf" "$NS/c" "$NS/confglobal" "$NS/all"; do
        ( cd "$d" && "$CYTHON" --cplus namespaces.pxd ) >"$d/cython.log" 2>&1 || ok=0
      done
      ( cd "$NS/e_only" && "$CYTHON" --cplus namespaces_empty.pxd ) >"$NS/e_only/cython.log" 2>&1 || ok=0
      if [[ $ok -eq 1 ]]; then
        printf 'OK    %-24s a / c / global / a+c via config / unfiltered  [cython OK]\n' "$name"
      else
        printf 'NG    %-24s [cython FAIL -> %s]\n' "$name" "$NS"; status=1
      fi
    else
      printf 'OK    %-24s a / c / global / a+c via config / unfiltered  [cython skipped]\n' "$name"
    fi
  else
    printf 'NG    %-24s generation failed\n' "$name"; status=1
  fi
else
  printf 'NG    %-24s tests/input_options/namespaces.h missing\n' "namespaces"; status=1
fi

# ---- nested types inside a class (#62): headers below the extern-block
# level drop `cdef`, a struct holding a nested type promotes, a scoped enum
# keeps `class`, and a nested type leaves the ENCLOSING class's access
# tracking alone
if [[ -f "$ROOT/tests/input_options/nested_types.h" ]]; then
  name="nested_types"
  NT="$OUT/nested_types"; mkdir -p "$NT"
  if "$TOOL" --output_dir "$NT" --xml_dir "" --std "$STD" \
        "$ROOT/tests/input_options/nested_types.h" >"$NT/gen.log" 2>&1; then
    nt="$NT/nested_types.pxd"
    bad=""
    grep -q '^        cdef ' "$nt" && bad="$bad nested-cdef"
    grep -q '^        struct In:$' "$nt" || bad="$bad nested-struct"
    grep -q '^        enum Mode:$' "$nt" || bad="$bad nested-enum"
    grep -q '^        enum class Kind:$' "$nt" || bad="$bad nested-enum-class"
    grep -q '^        cppclass Inner:$' "$nt" || bad="$bad nested-cppclass"
    grep -q '^    cdef enum class Top:$' "$nt" || bad="$bad scoped-enum"
    grep -q '^    cdef cppclass S:$' "$nt" || bad="$bad struct-not-promoted"
    grep -q '^    cdef cppclass Box\[T\]:$' "$nt" || bad="$bad template-class"
    grep -q '^        struct Item:$' "$nt" || bad="$bad template-nested-struct"
    # access state: private members after a nested struct used to leak, and
    # public ones after a nested class (with its own `public:`) must survive
    grep -q 'hidden' "$nt" && bad="$bad private-leaked"
    grep -q 'secret' "$nt" && bad="$bad inner-private-leaked"
    grep -q 'int after_struct() nogil const$' "$nt" || bad="$bad public-after-struct-lost"
    grep -q 'int after_inner() nogil$' "$nt" || bad="$bad public-after-inner-lost"
    grep -q 'int shown() nogil const$' "$nt" || bad="$bad inner-public-lost"
    grep -q '# skipped' "$nt" && bad="$bad skipped"
    if [[ -n "$bad" ]]; then
      printf 'NG    %-24s unexpected emission:%s\n' "$name" "$bad"; status=1
    elif [[ -n "$CYTHON" && "$CYTHON" != "skip" && -x "$CYTHON" ]]; then
      printf '# distutils: language = c++\nfrom nested_types cimport K, S, Top, Box\ndef f():\n    cdef K k\n    cdef K.In i = k.get()\n    cdef S s\n    cdef Box[int] b\n    cdef Box[int].Item it = b.first()\n    return i.q + s.nested.n + it.value\n' > "$NT/use_nested.pyx"
      if ( cd "$NT" && "$CYTHON" --cplus nested_types.pxd && "$CYTHON" --cplus use_nested.pyx ) >"$NT/cython.log" 2>&1; then
        printf 'OK    %-24s nested struct/enum/class, promotion, access  [cython OK]\n' "$name"
      else
        printf 'NG    %-24s [cython FAIL -> %s]\n' "$name" "$NT"; status=1
      fi
    else
      printf 'OK    %-24s nested struct/enum/class, promotion, access  [cython skipped]\n' "$name"
    fi
  else
    printf 'NG    %-24s generation failed\n' "$name"; status=1
  fi
else
  printf 'NG    %-24s tests/input_options/nested_types.h missing\n' "nested_types"; status=1
fi

# ---- enumerator values (#83): a lone literal is printed, an expression is
# left out -- `1 << 3` came out as 3, `6 - 1` as -1
name="enum_values"
EV="$OUT/enum_values"; mkdir -p "$EV"
if "$TOOL" --output_dir "$EV" --xml_dir "" --std "$STD" \
      "$ROOT/tests/input_options/enum_values.h" >"$EV/gen.log" 2>&1; then
  ev="$EV/enum_values.pxd"
  bad=""
  for want in 'SHIFT' 'MINUS' 'INVERTED' 'PARENS = 7' 'HEX = 0x1F' 'SUFFIX = 5' \
              'NEGATIVE = -2' 'SEPARATED = 1000' 'LETTER' 'SIZE' 'NEGATED' 'LAST = 3' \
              'HARRIS = 1' 'NOBLE' 'SHIFTED' 'BELOW = -3' 'FROM' 'PARAM' 'BYTES' 'A = 5' 'B'; do
    grep -q "^ *$want\$" "$ev" || bad="$bad [$want]"
  done
  if [[ -n "$bad" ]]; then
    printf 'NG    %-24s missing:%s\n' "$name" "$bad"; status=1
  elif [[ -n "$CYTHON" && "$CYTHON" != "skip" && -x "$CYTHON" ]]; then
    if ( cd "$EV" && "$CYTHON" --cplus enum_values.pxd ) >"$EV/cython.log" 2>&1; then
      printf 'OK    %-24s literals kept, expressions left out  [cython OK]\n' "$name"
    else
      printf 'NG    %-24s [cython FAIL -> %s]\n' "$name" "$EV"; status=1
    fi
  else
    printf 'OK    %-24s literals kept, expressions left out  [cython skipped]\n' "$name"
  fi
else
  printf 'NG    %-24s generation failed\n' "$name"; status=1
fi

# ---- qualifiers are whole names (#84): `n::` came off `In::Q` as well,
# leaving `IQ`, and `other::n::Y` became `otherY`
name="qualifier_boundaries"
QB="$OUT/qualifier_boundaries"; mkdir -p "$QB"
if "$TOOL" --output_dir "$QB" --xml_dir "" --std "$STD" \
      "$ROOT/tests/input_options/qualifier_boundaries.h" >"$QB/gen.log" 2>&1; then
  qb="$QB/qualifier_boundaries.pxd"
  bad=""
  grep -q '# skipped' "$qb" && bad="$bad [skipped]"
  for want in 'In.Q q' 'In.T t' 'Outer.Bin.Q q' 'Outer.Bin bin' 'In.T make() nogil' \
              'In.Q kind(const In.T& t, const X& x) nogil' \
              'X own(const In.T\* t) nogil' 'In.T own_nested() nogil' 'Y foreign() nogil'; do
    grep -q "^ *$want\$" "$qb" || bad="$bad [$want]"
  done
  if [[ -n "$bad" ]]; then
    printf 'NG    %-24s missing:%s\n' "$name" "$bad"; status=1
  elif [[ -n "$CYTHON" && "$CYTHON" != "skip" && -x "$CYTHON" ]]; then
    printf '# distutils: language = c++\nfrom qualifier_boundaries cimport In, Outer, X, make, kind, own\ndef f():\n    cdef In.T t = make()\n    cdef X x = own(&t)\n    cdef Outer[int] o\n    return <int>kind(t, x) + <int>o.bin.q\n' > "$QB/use_qualifiers.pyx"
    if ( cd "$QB" && "$CYTHON" --cplus qualifier_boundaries.pxd && "$CYTHON" --cplus use_qualifiers.pyx ) >"$QB/cython.log" 2>&1; then
      printf 'OK    %-24s namespaces removed as whole names  [cython OK]\n' "$name"
    else
      printf 'NG    %-24s [cython FAIL -> %s]\n' "$name" "$QB"; status=1
    fi
  else
    printf 'OK    %-24s namespaces removed as whole names  [cython skipped]\n' "$name"
  fi
else
  printf 'NG    %-24s generation failed\n' "$name"; status=1
fi

# --- real-PCL sweep (auto-skips without a PCL install; gates with one) -----
# -f, not -x: the script is invoked through `bash`, so a checkout that drops
# the exec bit (Windows, zip export, core.fileMode=false) must not silently
# remove the gate. Say so if it is missing at all.
if [[ -f "$ROOT/tests/sweep_real_pcl.sh" ]]; then
  if bash "$ROOT/tests/sweep_real_pcl.sh"; then :; else status=1; fi
else
  printf 'NG    %-24s tests/sweep_real_pcl.sh missing\n' "sweep"
  status=1
fi

exit $status
