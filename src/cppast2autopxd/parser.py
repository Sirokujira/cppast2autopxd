"""libclang-based parser backend.

Parses a C++ header with clang.cindex and lowers the exported declarations
into the backend-agnostic IR (:mod:`cppast2autopxd.ir`).

Design notes
------------
* The target header is parsed through a synthetic wrapper TU
  (``#include "<header>"``) so ``#pragma once`` and include guards behave
  exactly as in a normal compilation — headers that are transitively
  re-included by their own ``impl/*.hpp`` files parse fine.
* Only cursors located in the target header itself are exported; includes
  are parsed (so types resolve) but not re-declared.
* Private/protected members, deleted/move members, rvalue-reference and
  function-pointer signatures, specializations, member templates and other
  non-declarable constructs are skipped, each with a recorded warning, so a
  generation run is reproducible and auditable.
* Anonymous unions/structs (ubiquitous in PCL point types) are flattened into
  their enclosing class: for declaration purposes Cython only needs member
  names and types, the real memory layout always comes from the C++ header.
* Type names must resolve against what the pxd actually declares (or maps):
  when a sugared spelling references something from an included header, the
  canonical spelling is tried before giving up, so ``uindex_t`` resolves to
  ``unsigned int`` and ``Indices`` to ``vector[int]``.
"""

from __future__ import annotations

import functools
import glob
import os
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass, field as dc_field
from typing import Dict, List, Optional, Set

from clang import cindex
from clang.cindex import CursorKind, TypeKind, AccessSpecifier

from . import ir
from .names import declared_name, is_reserved, is_reserved_type, safe_name
from .typemap import TypeMapper, UnsupportedTypeError

#: C++ operator methods Cython can declare inside a cppclass.
_SUPPORTED_OPERATORS = {
    "operator+", "operator-", "operator*", "operator/", "operator%",
    "operator&", "operator|", "operator^", "operator<<", "operator>>",
    "operator==", "operator!=", "operator<", "operator>", "operator<=",
    "operator>=", "operator++", "operator--", "operator()", "operator[]",
    "operator=", "operator!", "operator~", "operator,",
}

_RECORDS = {
    CursorKind.CLASS_DECL, CursorKind.STRUCT_DECL, CursorKind.UNION_DECL,
    CursorKind.CLASS_TEMPLATE,
    CursorKind.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION,
}

_WRAPPER_NAME = "__cppast2autopxd_wrapper.cpp"


@dataclass
class ParseOptions:
    """Options controlling one parse+lower run."""

    include_dirs: List[str] = dc_field(default_factory=list)
    defines: List[str] = dc_field(default_factory=list)
    std: str = "c++14"
    # "c++" or "c" (plain C headers: no namespaces, stdbool.h's bool, ...).
    language: str = "c++"
    # Export simple object-like integer macro constants as an anonymous enum.
    macros: bool = True
    extra_args: List[str] = dc_field(default_factory=list)
    # Namespaces to export; empty means every namespace found in the file.
    namespaces: List[str] = dc_field(default_factory=list)
    # Whitelist/blacklist of top-level entity names (unqualified).
    include_names: List[str] = dc_field(default_factory=list)
    exclude_names: List[str] = dc_field(default_factory=list)
    # Header path to write into ``cdef extern from"..."``; defaults to the
    # parsed file's basename.
    extern_from: Optional[str] = None


class ParseError(Exception):
    """Raised when libclang reports fatal diagnostics."""


@functools.lru_cache(maxsize=1)
def _configure_libclang() -> None:
    """Point clang.cindex at a libclang that MATCHES the platform toolchain.

    The pip ``libclang`` wheel lags the platform compilers; mixing it with a
    newer toolchain's builtin headers breaks (Xcode 21 headers use macros
    libclang 18 does not predefine; MSVC's STL static-asserts on the clang
    version). On macOS/Windows the platform toolchain ships its own
    libclang — use that so parser and headers always agree. Override with
    ``CPPAST2AUTOPXD_LIBCLANG=<path to libclang shared library>``.
    """
    candidates = []
    override = os.environ.get("CPPAST2AUTOPXD_LIBCLANG")
    if override:
        candidates.append(override)
    elif sys.platform == "darwin":
        try:
            out = subprocess.run(
                ["xcrun", "--find", "clang"],
                capture_output=True, text=True, timeout=10,
            )
            if out.returncode == 0 and out.stdout.strip():
                toolchain_lib = os.path.normpath(os.path.join(
                    os.path.dirname(out.stdout.strip()), "..", "lib",
                    "libclang.dylib",
                ))
                candidates.append(toolchain_lib)
        except (OSError, subprocess.SubprocessError):
            pass
        candidates.append(
            "/Library/Developer/CommandLineTools/usr/lib/libclang.dylib"
        )
    elif sys.platform == "win32":
        clang_exe = shutil.which("clang")
        if clang_exe:
            candidates.append(
                os.path.join(os.path.dirname(clang_exe), "libclang.dll")
            )
        candidates.append(r"C:\Program Files\LLVM\bin\libclang.dll")
    for cand in candidates:
        if cand and os.path.isfile(cand):
            try:
                cindex.Config.set_library_file(cand)
            except Exception:
                pass
            break


@functools.lru_cache(maxsize=1)
def _platform_args() -> tuple:
    """Platform-required compile args: macOS needs the SDK sysroot or the
    standard library headers are simply not found (SDKROOT overrides).

    Windows needs MSVC's STL to accept the libclang at hand: the STL
    static_asserts a minimum Clang (error STL1000; Visual Studio 18 wants
    Clang 22), and Visual Studio updates sooner than the libclang wheel.
    The define is the STL's own switch for skipping that check; only
    declarations are read here, nothing is compiled."""
    if sys.platform == "win32":
        return ("-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH",)
    if sys.platform != "darwin":
        return ()
    sdk = os.environ.get("SDKROOT", "")
    if not sdk:
        try:
            out = subprocess.run(
                ["xcrun", "--show-sdk-path"],
                capture_output=True, text=True, timeout=10,
            )
            if out.returncode == 0:
                sdk = out.stdout.strip()
        except (OSError, subprocess.SubprocessError):
            sdk = ""
    if sdk and os.path.isdir(sdk):
        return ("-isysroot", sdk)
    return ()


@functools.lru_cache(maxsize=1)
def _builtin_include_args() -> tuple:
    """Locate clang's builtin headers (stddef.h & co).

    The pip ``libclang`` wheel ships only the shared library, so the resource
    directory containing clang's builtin headers has to be discovered from a
    system clang installation.  Overridable via the environment variable
    ``CPPAST2AUTOPXD_RESOURCE_DIR``.
    """
    override = os.environ.get("CPPAST2AUTOPXD_RESOURCE_DIR")
    if override:
        return (f"-resource-dir={override}",)

    clang_exe = shutil.which("clang") or shutil.which("clang++")
    if clang_exe:
        try:
            out = subprocess.run(
                [clang_exe, "-print-resource-dir"],
                capture_output=True,
                text=True,
                timeout=10,
            )
            resource_dir = out.stdout.strip()
            if out.returncode == 0 and os.path.isdir(resource_dir):
                return (f"-resource-dir={resource_dir}",)
        except (OSError, subprocess.SubprocessError):
            pass

    # Fall back to well-known llvm install layouts.
    candidates = sorted(
        glob.glob("/usr/lib/llvm-*/lib/clang/*")
        + glob.glob("/usr/lib/clang/*")
        + glob.glob("/usr/local/opt/llvm/lib/clang/*")
    )
    for cand in reversed(candidates):
        if os.path.isfile(os.path.join(cand, "include", "stddef.h")):
            return (f"-resource-dir={cand}",)
    return ()


def parse_header(path: str, options: ParseOptions, mapper: TypeMapper) -> ir.Module:
    """Parse *path* and lower it into an :class:`ir.Module`."""
    if not os.path.isfile(path):
        raise ParseError(f"header not found: {path}")
    main_abs = os.path.realpath(path)

    std = options.std
    if options.language == "c" and std.startswith("c++"):
        std = "c11"

    _configure_libclang()
    index = cindex.Index.create()
    args = ["-x", options.language, f"-std={std}"]
    # clang knows wcschr & co. as builtins and reports `int *` for their
    # `wchar_t *`.
    args.append("-fno-builtin")
    args += list(_platform_args())
    args += list(_builtin_include_args())
    args += [f"-I{d}" for d in options.include_dirs]
    args += [f"-D{d}" for d in options.defines]
    args += options.extra_args

    parse_flags = cindex.TranslationUnit.PARSE_SKIP_FUNCTION_BODIES
    wrapper = f'#include "{main_abs}"\n'
    undefined: Set[str] = set()
    if options.macros:
        # libclang has no cursor for #undef, and the header's text does not
        # tell whether one is in an active #if: let clang answer.
        with open(main_abs, encoding="utf-8", errors="replace") as f:
            undefined = set(_UNDEF_RE.findall(f.read()))
        for name in sorted(undefined):
            wrapper += (f"#ifdef {name}\n#define {_STILL_DEFINED}{name}\n"
                        "#endif\n")
        parse_flags |= cindex.TranslationUnit.PARSE_DETAILED_PROCESSING_RECORD

    try:
        tu = index.parse(
            _WRAPPER_NAME,
            args=args,
            unsaved_files=[(_WRAPPER_NAME, wrapper)],
            options=parse_flags,
        )
    except cindex.TranslationUnitLoadError as err:
        raise ParseError(f"libclang failed to parse {path}: {err}") from err

    module = ir.Module(
        extern_from=options.extern_from or os.path.basename(path)
    )

    fatal = []
    for diag in tu.diagnostics:
        if diag.severity >= cindex.Diagnostic.Error:
            fatal.append(str(diag))
        elif diag.severity == cindex.Diagnostic.Warning:
            module.warnings.append(f"clang: {diag.spelling}")
    if fatal:
        raise ParseError(
            "libclang reported errors while parsing "
            f"{path}:\n  " + "\n  ".join(fatal)
        )

    lowering = _Lowering(module, options, mapper, main_abs)
    lowering.collect_header_types(tu.cursor)
    lowering.visit_children(tu.cursor, namespace="")
    if options.macros:
        undefined -= {
            c.spelling[len(_STILL_DEFINED):] for c in tu.cursor.get_children()
            if c.kind == CursorKind.MACRO_DEFINITION
            and c.spelling.startswith(_STILL_DEFINED)
        }
        _collect_macro_constants(tu, module, main_abs, undefined)
    # A --namespace that selects nothing used to yield an empty pxd with
    # exit 0.  "Matched" means a block with declarations came out for it,
    # not that the namespace exists: one holding only a using-directive or
    # an alias exports nothing either, and the macro pass above can supply
    # the file-level block by itself.  Same wording as the C++ tool so a
    # consumer greps one string.
    emitted = {b.namespace for b in module.blocks if b.entities}
    for ns in options.namespaces:
        if ns not in emitted:
            module.warnings.append(
                f"--namespace '{ns or '::'}' matched no extern block in this header"
            )
    return module


#: Integer literal (dec/hex/oct/bin) with optional C suffixes.
_INT_LITERAL_RE = re.compile(r"(0[xX][0-9a-fA-F]+|0[bB][01]+|\d+)[uUlL]*$")


def _simple_int(tokens: List[str]) -> Optional[str]:
    """The integer literal *tokens* spell -- one sign, one level of
    parentheses allowed -- or None for any other expression."""
    if len(tokens) >= 3 and tokens[0] == "(" and tokens[-1] == ")":
        tokens = tokens[1:-1]
    sign = ""
    if tokens and tokens[0] in ("-", "+"):
        sign = tokens[0].strip("+")
        tokens = tokens[1:]
    if len(tokens) != 1:
        return None
    m = _INT_LITERAL_RE.match(tokens[0].replace("'", ""))
    return sign + m.group(1) if m else None


_UNDEF_RE = re.compile(r"^[ \t]*#[ \t]*undef[ \t]+(\w+)", re.MULTILINE)
_STILL_DEFINED = "CPPAST2AUTOPXD_DEFINED_"


def _collect_macro_constants(
    tu, module: ir.Module, main_file: str, undefined: Set[str]
) -> None:
    """Export ``#define NAME <int>`` macros as an anonymous enum block.

    Only simple object-like macros whose replacement is a (possibly signed
    or parenthesized) integer literal qualify — the reliable subset that an
    anonymous ``cdef enum:`` can carry.
    """
    items: Dict[str, ir.EnumItem] = {}
    for cursor in tu.cursor.get_children():
        if cursor.kind != CursorKind.MACRO_DEFINITION:
            continue
        loc = cursor.location
        if loc.file is None or os.path.realpath(loc.file.name) != main_file:
            continue
        tokens = [t.spelling for t in cursor.get_tokens()]
        if len(tokens) < 2 or tokens[0] != cursor.spelling:
            continue
        value = _simple_int(tokens[1:])
        if value is None:
            continue
        name = cursor.spelling
        items.pop(name, None)  # redefined: the last one counts
        if name in undefined:
            warning = f"{name}: skipped (macro undefined again)"
            if warning not in module.warnings:
                module.warnings.append(warning)
            continue
        items[name] = ir.EnumItem(name=name, value=value)
    if items:
        block = ir.NamespaceBlock(namespace="")
        block.entities.append(ir.Enum(name="", items=list(items.values())))
        module.blocks.append(block)


_TYPE_DECLARATIONS = (
    CursorKind.CLASS_DECL, CursorKind.STRUCT_DECL, CursorKind.UNION_DECL,
    CursorKind.ENUM_DECL, CursorKind.CLASS_TEMPLATE, CursorKind.TYPEDEF_DECL,
    CursorKind.TYPE_ALIAS_DECL,
)
#: Declarations whose children belong to the enclosing scope of types.
_TRANSPARENT = (
    CursorKind.NAMESPACE, CursorKind.UNEXPOSED_DECL,
    getattr(CursorKind, "LINKAGE_SPEC", CursorKind.UNEXPOSED_DECL),
)
#: The name in the type mapper's "not declared" message.
_UNDECLARED_RE = re.compile(r"'(\w+)' is not declared in this pxd")


def _named_by_typedef(cursor) -> bool:
    """Whether a record's name is its typedef's: ``typedef struct {} X;``.

    Newer libclang report such a record under that name; only the USR tells
    it from ``struct X`` (``c:@SA@X``, not ``c:@S@X``).
    """
    return re.search(r"@[SUE]A@\w+$", cursor.get_usr() or "") is not None


class _SkipEntity(Exception):
    def __init__(self, reason: str):
        self.reason = reason
        super().__init__(reason)


class _Lowering:
    def __init__(
        self,
        module: ir.Module,
        options: ParseOptions,
        mapper: TypeMapper,
        main_file: str,
    ):
        self.module = module
        self.options = options
        self.mapper = mapper
        self.main_file = main_file
        # Names of records/enums/typedefs declared so far.  Shared with the
        # type mapper so bare identifiers only resolve against what this pxd
        # really declares (plus cimports/substitutions).
        self.declared: Set[str] = mapper.known_names
        # Records lowered so far by clang USR, so that one later used as a
        # base can be found again.
        self._records: Dict[str, ir.Class] = {}
        # Forward declarations waiting for their definition, by USR.
        self._forwards: Dict[str, ir.Forward] = {}
        # Definitions already emitted at the place of a forward declaration.
        self._hoisted: Set[str] = set()
        # Every type name the header itself declares, wherever it does.
        self._header_types: Set[str] = set()
        # Class templates being lowered, outermost first.
        self._template_depth = 0
        # Names of the classes being lowered, outermost first.
        self._class_path: List[str] = mapper.class_path
        # Typedefs a class declares or inherits, by dotted path.
        self._typedef_names: Dict[str, Set[str]] = {}
        # Those of them that mean another type than the pxd's name does,
        # because a derived class redefined them (see `inherited`).
        self._redefined: Dict[str, Set[str]] = {}

    # ------------------------------------------------------------ traversal
    def collect_header_types(self, cursor) -> None:
        for child in cursor.get_children():
            if not self._in_main_file(child):
                continue
            if child.kind in _TYPE_DECLARATIONS:
                self._header_types.add(child.spelling)
            elif child.kind in _TRANSPARENT:
                self.collect_header_types(child)

    def visit_children(self, cursor, namespace: str) -> None:
        for child in cursor.get_children():
            if not self._in_main_file(child):
                continue
            self._visit(child, namespace)

    def _visit(self, cursor, namespace: str) -> None:
        kind = cursor.kind
        if kind == CursorKind.NAMESPACE:
            name = cursor.spelling
            if not name or name.startswith("("):
                # `namespace { ... }`: its members are used as if they
                # belonged to the enclosing namespace.
                self.visit_children(cursor, namespace)
                return
            inner = f"{namespace}::{name}" if namespace else name
            # Register both the full namespace path and its top component so
            # qualified spellings strip correctly at any nesting depth.
            self.mapper.local_namespaces.add(inner)
            self.mapper.local_namespaces.add(inner.split("::")[0])
            self.visit_children(cursor, inner)
            return

        if not self._namespace_selected(namespace):
            return

        try:
            if kind in (CursorKind.CLASS_DECL, CursorKind.STRUCT_DECL):
                self._visit_record(cursor, namespace)
            elif kind == CursorKind.CLASS_TEMPLATE_PARTIAL_SPECIALIZATION:
                raise _SkipEntity(
                    f"partial specialization {cursor.displayname!r} "
                    "(Cython declares only the primary template)"
                )
            elif kind == CursorKind.UNION_DECL:
                if not cursor.is_definition():
                    self._visit_record(cursor, namespace)
                elif (
                    not cursor.is_anonymous()
                    and self._name_selected(cursor.spelling)
                ):
                    self._check_type_name(cursor.spelling)
                    self._add(namespace, self._lower_union(cursor))
            elif kind == CursorKind.CLASS_TEMPLATE:
                if not self._name_selected(cursor.spelling):
                    return
                if not cursor.is_definition():
                    self._hoist_template(cursor, namespace)
                elif cursor.get_usr() not in self._hoisted:
                    self._check_type_name(cursor.spelling)
                    self._add(namespace, self._lower_class(cursor, template=True))
            elif kind == CursorKind.ENUM_DECL:
                if not cursor.is_definition():
                    # `enum class E : int;`: an enum depends on nothing, so
                    # its definition can simply go here.
                    definition = cursor.get_definition()
                    if definition is None or not self._in_main_file(definition):
                        return
                    cursor = definition
                if cursor.get_usr() not in self._hoisted or not cursor.spelling:
                    self._hoisted.add(cursor.get_usr())
                    self._check_type_name(cursor.spelling)
                    enum = self._lower_enum(cursor)
                    if self._name_selected(enum.name) or not enum.name:
                        self._add(namespace, enum)
            elif kind in (CursorKind.TYPEDEF_DECL, CursorKind.TYPE_ALIAS_DECL):
                if self._name_selected(cursor.spelling):
                    self._add(namespace, self._lower_typedef(cursor))
            elif kind == CursorKind.FUNCTION_DECL:
                if self._name_selected(cursor.spelling):
                    self._add(namespace, self._lower_function(cursor))
            elif kind == CursorKind.VAR_DECL:
                if self._name_selected(cursor.spelling):
                    self._add(namespace, self._lower_variable(cursor))
            elif kind == CursorKind.FUNCTION_TEMPLATE:
                if cursor.semantic_parent.kind in _RECORDS:
                    # The out-of-class definition of a member template: the
                    # class has declared it already.
                    return
                if self._name_selected(cursor.spelling):
                    self._add(
                        namespace, self._lower_function_template(cursor)
                    )
            elif kind == CursorKind.TYPE_ALIAS_TEMPLATE_DECL:
                raise _SkipEntity(
                    f"alias template {cursor.spelling!r} "
                    "(not declarable in Cython pxd)"
                )
            # extern "C" / extern "C++" blocks -> recurse transparently.
            elif kind in (
                CursorKind.UNEXPOSED_DECL,
                getattr(CursorKind, "LINKAGE_SPEC", CursorKind.UNEXPOSED_DECL),
            ):
                self.visit_children(cursor, namespace)
        except _SkipEntity as skip:
            self.module.warnings.append(f"skipped: {skip.reason}")
        except UnsupportedTypeError as err:
            self.module.warnings.append(
                f"skipped {cursor.spelling!r}: {err}"
            )

    def _visit_record(self, cursor, namespace: str) -> None:
        name = cursor.spelling
        if cursor.is_definition() and cursor.is_anonymous():
            # `typedef struct {...} Name;` — the typedef visit names and
            # lowers it; a truly anonymous top-level record is unreachable.
            return
        if not cursor.is_definition():
            # Forward declaration.  When the definition follows in this same
            # file it will be lowered there; otherwise declare the name as
            # an opaque type so pointer/reference uses stay valid.
            definition = cursor.get_definition()
            if definition is not None and self._in_main_file(definition):
                self._forward_declare(cursor, namespace)
                return
            if name and self._name_selected(name) and name not in self.declared:
                self._check_type_name(name)
                self.declared.add(name)
                self.mapper.members.setdefault(name, set())
                self._add(
                    namespace,
                    ir.Class(
                        name=name,
                        # C has no classes; an opaque C record is a struct.
                        is_pod_struct=self.options.language == "c",
                    ),
                )
            return
        if not self._name_selected(name):
            return
        self._check_type_name(name)
        # Explicit full specializations reuse the primary template's name;
        # emitting them would declare a duplicate plain class.
        n_targs = getattr(cursor, "get_num_template_arguments", lambda: -1)()
        if n_targs >= 0:
            raise _SkipEntity(
                f"explicit specialization {cursor.displayname!r} "
                "(Cython declares only the primary template)"
            )
        self._add(namespace, self._lower_class(cursor, template=False))

    def _forward_declare(self, cursor, namespace: str) -> None:
        """``class B;`` lets the declarations up to the definition name B."""
        name, usr = cursor.spelling, cursor.get_usr()
        is_specialization = getattr(
            cursor, "get_num_template_arguments", lambda: -1)() >= 0
        if (
            is_specialization or usr in self._forwards or usr in self._records
            or not self._name_selected(name) or is_reserved_type(name)
        ):
            return
        self.declared.add(name)
        self.mapper.members.setdefault(name, set())
        self._forwards[usr] = ir.Forward(name=name)
        self._add(namespace, self._forwards[usr])

    def _register_record(self, cursor, cls: ir.Class) -> None:
        usr = cursor.get_usr()
        self._records[usr] = cls
        if usr in self._forwards:
            self._forwards[usr].definition = cls

    def _hoist_template(self, cursor, namespace: str) -> None:
        """``template <class T> class X;``: declare the definition here.

        A template cannot be forward-declared like a class: cython crashes on
        ``X[int]`` before it has seen the body.  Where the definition itself
        needs a type the header declares only further down, it stays in its
        place, and what uses X before that is skipped with a warning.
        """
        usr = cursor.get_usr()
        definition = cursor.get_definition()
        if usr in self._hoisted or is_reserved_type(cursor.spelling):
            return
        if definition is None or not self._in_main_file(definition):
            if cursor.spelling not in self.declared:
                self._hoisted.add(usr)
                self._add(namespace, self._lower_class(cursor, template=True))
            return
        if usr in self._records:
            return
        declared, records = set(self.declared), dict(self._records)
        n_warnings = len(self.module.warnings)
        cls = self._lower_class(definition, template=True)
        missing = {
            name
            for warning in self.module.warnings[n_warnings:]
            for name in _UNDECLARED_RE.findall(warning)
        }
        if missing & (self._header_types - declared):
            del self.module.warnings[n_warnings:]
            self.declared.clear()
            self.declared.update(declared)
            self._records = records
            return
        self._hoisted.add(usr)
        self._add(namespace, cls)

    # ------------------------------------------------------------- lowering
    def _lower_class(self, cursor, template: bool) -> ir.Class:
        cls = ir.Class(name=cursor.spelling,
                       typedef_name=_named_by_typedef(cursor))
        if self._class_path:
            # A nested class: C++ finds its bare name inside the outer one
            # only.
            self.mapper.scopes[-1].add(cursor.spelling)
        else:
            self.declared.add(cursor.spelling)
        self._class_path.append(cursor.spelling)
        path = ".".join(self._class_path)
        members = self.mapper.members[path] = set()
        template_params = self.mapper.template_params[path] = []
        typedefs = self._typedef_names[path] = set()
        inherited: Set[str] = set()
        redefined = self._redefined[path] = set()

        children = list(cursor.get_children())

        # Records that are the *type of a named field* (``union {...} u;``)
        # must not be flattened into the parent — their members live behind
        # the field name in C++.  Truly anonymous members have no such
        # sibling FIELD_DECL.
        field_type_hashes = {
            ch.type.get_declaration().hash
            for ch in children
            if ch.kind == CursorKind.FIELD_DECL
        }

        # Class-local scope: template parameters now, nested type names and
        # member typedef names as they are lowered (pass order matches the
        # emitter's declare-before-use emission order).
        scope: Set[str] = set()
        self.mapper.push_scope(scope)
        self.mapper.aliases.append({})
        self._template_depth += template
        try:
            # ---- template parameters and bases
            for child in children:
                kind = child.kind
                if kind in (
                    CursorKind.TEMPLATE_TYPE_PARAMETER,
                    CursorKind.TEMPLATE_NON_TYPE_PARAMETER,
                ):
                    if any(t.spelling == "..." for t in child.get_tokens()):
                        raise _SkipEntity(
                            f"variadic class template {cursor.spelling!r} "
                            "(parameter packs not declarable in Cython)"
                        )
                    # Non-type parameters are declared by NAME (Cython's
                    # numeric-template-parameter convention, e.g.
                    # VectorD[ScalarT, dimension_t]); defaulted parameters
                    # must carry `=*` (the one legitimate use of that
                    # marker) or use sites passing fewer arguments fail.
                    param = (child.spelling
                             or f"Unnamed{len(cls.template_params)}")
                    scope.add(param)
                    template_params.append(param)
                    if any(t.spelling == "=" for t in child.get_tokens()):
                        param += "=*"
                    cls.template_params.append(param)
                elif kind == CursorKind.TEMPLATE_TEMPLATE_PARAMETER:
                    raise _SkipEntity(
                        f"class template {cursor.spelling!r} uses a "
                        "template template parameter "
                        "(not declarable in Cython)"
                    )
                elif kind == CursorKind.CXX_BASE_SPECIFIER:
                    if child.access_specifier == AccessSpecifier.PUBLIC:
                        try:
                            cls.bases.append(self._type(child.type))
                            self._promote_base(child.type)
                            base = cls.bases[-1].split("[")[0]
                            inherited |= self._typedef_names.get(base, set())
                            redefined |= self._redefined.get(base, set())
                        except UnsupportedTypeError as err:
                            self.module.warnings.append(
                                f"{cursor.spelling}: dropped base class: {err}"
                            )

            defined_here = {
                child.get_usr() for child in children
                if child.kind in _RECORDS and child.is_definition()
            }
            forwards: Dict[str, ir.Forward] = {}

            # ---- pass 1: nested types (enums, classes, unions)
            for child in children:
                if not self._is_public(child):
                    continue
                kind = child.kind
                try:
                    if (
                        kind in (
                            CursorKind.ENUM_DECL,
                            CursorKind.UNION_DECL,
                            CursorKind.CLASS_DECL,
                            CursorKind.STRUCT_DECL,
                        )
                        and child.is_definition()
                        and not child.is_anonymous()
                    ):
                        self._check_type_name(child.spelling)
                    if kind == CursorKind.ENUM_DECL and child.is_definition():
                        enum = self._lower_enum(child, register=False)
                        cls.enums.append(enum)
                        if enum.name:
                            scope.add(enum.name)
                            members.add(enum.name)
                    elif kind == CursorKind.UNION_DECL and child.is_definition():
                        if child.is_anonymous():
                            continue  # handled with fields (flattening)
                        nested = self._lower_union(child, register=False)
                        cls.nested_classes.append(nested)
                        scope.add(nested.name)
                        members.add(nested.name)
                    elif kind in (CursorKind.CLASS_DECL, CursorKind.STRUCT_DECL):
                        usr = child.get_usr()
                        if (not child.is_definition()
                                and usr in defined_here - set(forwards)
                                and child.spelling not in scope
                                and not is_reserved_type(child.spelling)):
                            # Lets the siblings before the definition name it.
                            forwards[usr] = ir.Forward(name=child.spelling)
                            cls.nested_classes.append(forwards[usr])
                            scope.add(child.spelling)
                            members.add(child.spelling)
                        elif child.is_definition() and not child.is_anonymous():
                            try:
                                nested = self._lower_class(
                                    child, template=False)
                            except _SkipEntity:
                                scope.discard(child.spelling)
                                raise
                            cls.nested_classes.append(nested)
                            members.add(nested.name)
                            if usr in forwards:
                                forwards[usr].definition = nested
                    elif kind == CursorKind.CLASS_TEMPLATE:
                        raise _SkipEntity("nested class template")
                except (UnsupportedTypeError, _SkipEntity) as err:
                    reason = getattr(err, "reason", None) or str(err)
                    self.module.warnings.append(
                        f"{cursor.spelling}.{child.spelling}: skipped ({reason})"
                    )

            # ---- pass 2: member typedefs
            for child in children:
                if not self._is_public(child):
                    continue
                if child.kind in (CursorKind.TYPEDEF_DECL, CursorKind.TYPE_ALIAS_DECL):
                    try:
                        self._check_type_name(child.spelling)
                        try:
                            underlying = self._type_or_function(
                                child.underlying_typedef_type
                            )
                            td = ir.MemberTypedef(
                                name=child.spelling, underlying=underlying
                            )
                        except UnsupportedTypeError:
                            fp = self._declarator(
                                child.underlying_typedef_type,
                                child.spelling, source_cursor=child,
                            )
                            if fp is None:
                                raise
                            td = ir.MemberTypedef(
                                name=child.spelling, underlying="", raw=fp
                            )
                        if child.spelling in inherited:
                            redefined.add(child.spelling)
                            # Cython rejects a typedef that hides one of a
                            # base class (PCL's Ptr).  Methods that use it
                            # get the type itself.
                            if td.raw:
                                raise _SkipEntity(
                                    "a base class has a typedef of this name")
                            self.mapper.aliases[-1][child.spelling] = (
                                td.underlying)
                            self.module.warnings.append(
                                f"{cursor.spelling}.{child.spelling}: skipped "
                                "(a base class has a typedef of this name, "
                                "which the pxd name refers to); its uses "
                                f"are written out as {td.underlying}"
                            )
                            continue
                        cls.typedefs.append(td)
                        scope.add(child.spelling)
                        members.add(child.spelling)
                        typedefs.add(child.spelling)
                    except (UnsupportedTypeError, _SkipEntity) as err:
                        self.module.warnings.append(
                            f"{cursor.spelling}.{child.spelling}: "
                            f"skipped ({err})"
                        )

            # ---- pass 3: constructors, fields, methods
            # const/non-const overload pairs collapse to one declaration
            # (Cython rejects two methods differing only in constness).
            seen_signatures: Set[tuple] = set()
            for child in children:
                if not self._is_public(child):
                    continue
                kind = child.kind
                try:
                    if kind == CursorKind.FIELD_DECL:
                        self._lower_field(child, cls)
                    elif kind in (
                        CursorKind.UNION_DECL,
                        CursorKind.STRUCT_DECL,
                    ) and child.is_anonymous() and child.is_definition():
                        if child.hash in field_type_hashes:
                            raise _SkipEntity(
                                "unnamed record typing a named field "
                                "(not declarable in Cython)"
                            )
                        self._flatten_anonymous(child, cls)
                    elif kind == CursorKind.CXX_METHOD:
                        method = self._lower_method(child)
                        if method is not None:
                            sig = (
                                method.name,
                                tuple(p.raw or p.type for p in method.params),
                            )
                            if sig not in seen_signatures:
                                seen_signatures.add(sig)
                                cls.methods.append(method)
                    elif kind == CursorKind.CONVERSION_FUNCTION:
                        cls.methods.append(self._lower_conversion(child))
                    elif kind == CursorKind.CONSTRUCTOR:
                        ctor = self._lower_constructor(child)
                        if ctor is not None:
                            cls.constructors.append(ctor)
                    elif kind == CursorKind.FUNCTION_TEMPLATE:
                        method = self._lower_method_template(child)
                        if method is not None:
                            cls.methods.append(method)
                    elif kind == CursorKind.VAR_DECL:
                        raise _SkipEntity(
                            f"static data member {child.spelling!r} (declare "
                            "it in a separate extern block with its "
                            "qualified name if needed)"
                        )
                    # DESTRUCTOR / access specifiers / static asserts: ignore.
                except (UnsupportedTypeError, _SkipEntity) as err:
                    reason = getattr(err, "reason", None) or str(err)
                    self.module.warnings.append(
                        f"{cursor.spelling}.{child.spelling}: skipped ({reason})"
                    )
        finally:
            self._template_depth -= template
            self._class_path.pop()
            self.mapper.aliases.pop()
            self.mapper.pop_scope()
        typedefs |= inherited
        # `Derived::X` from outside: not resolvable by name once redefined,
        # so that `_type` falls back to what it really is.
        members |= inherited
        members -= redefined

        has_members = bool(
            cls.methods or cls.constructors or cls.bases or cls.template_params
            or cls.typedefs or cls.nested_classes or cls.enums
        )
        cls.is_pod_struct = (
            cursor.kind == CursorKind.STRUCT_DECL and not template and not has_members
        )
        self._register_record(cursor, cls)
        return cls

    def _promote_base(self, base) -> None:
        """Declare a plain struct as a ``cppclass`` once it has a derived
        class: cython crashes on ``cdef cppclass Derived(SomeStruct)``."""
        declaration = base.get_canonical().get_declaration()
        record = self._records.get(declaration.get_usr())
        if record is not None:
            record.is_pod_struct = False

    @staticmethod
    def _check_type_name(name: str) -> None:
        """Skip a type whose name is reserved.  An alias would have to be
        applied to every use of the type as well, for a name no library
        that is used from Python is likely to pick."""
        if is_reserved_type(name):
            raise _SkipEntity(
                f"type name {name!r} is reserved in Cython"
            )

    def _lower_variable(self, cursor) -> ir.Variable:
        vtype, dims = self._array_dims(cursor.type)
        try:
            spelled = self._type(vtype)
        except UnsupportedTypeError:
            raw = self._declarator(
                vtype, declared_name(cursor.spelling), source_cursor=cursor
            )
            if raw is None or dims:
                raise
            return ir.Variable(type="", name=cursor.spelling, raw=raw)
        return ir.Variable(
            type=spelled, name=cursor.spelling, array_dims=dims
        )

    def _type_or_function(self, t) -> str:
        """The type a typedef names.  A function type (``typedef void
        cb(int);``) raises: it needs a declarator around the name."""
        if (t.get_canonical().kind in (TypeKind.FUNCTIONPROTO,
                                       TypeKind.FUNCTIONNOPROTO)
                and "(" in t.spelling):
            raise UnsupportedTypeError(f"function type {t.spelling!r}")
        return self._type(t)

    @staticmethod
    def _array_dims(vtype):
        """``int[2][3]`` -> (``int``, ``["2", "3"]``)."""
        dims: List[str] = []
        if vtype.kind == TypeKind.INCOMPLETEARRAY:
            dims.append("")
            vtype = vtype.get_array_element_type()
        while vtype.kind == TypeKind.CONSTANTARRAY:
            dims.append(str(vtype.get_array_size()))
            vtype = vtype.get_array_element_type()
        return vtype, dims

    def _lower_union(self, cursor, register: bool = True) -> ir.Class:
        """Lower a NAMED union to a fields-only ``cdef union`` declaration."""
        union = ir.Class(name=cursor.spelling, is_union=True,
                         typedef_name=_named_by_typedef(cursor))
        # Its nested types are not emitted, so `Outer.Cache` names nothing.
        self.mapper.members[".".join([*self._class_path, cursor.spelling])] = set()
        if register:
            self.declared.add(cursor.spelling)
            self._register_record(cursor, union)
        for child in cursor.get_children():
            if child.kind != CursorKind.FIELD_DECL:
                if child.kind in (
                    CursorKind.CXX_METHOD,
                    CursorKind.CONSTRUCTOR,
                ):
                    self.module.warnings.append(
                        f"union {cursor.spelling}: skipped member "
                        f"{child.spelling!r} (Cython unions hold fields only)"
                    )
                continue
            try:
                self._lower_field(child, union)
            except UnsupportedTypeError as err:
                self.module.warnings.append(
                    f"union {cursor.spelling}.{child.spelling}: skipped ({err})"
                )
        return union

    def _lower_field(self, cursor, cls: ir.Class) -> None:
        # Bit-fields emit as plain fields: Cython has no width syntax, but
        # access still compiles against the real header's layout.
        ftype = cursor.type
        dims: List[str] = []
        while ftype.kind == TypeKind.CONSTANTARRAY:
            dims.append(str(ftype.get_array_size()))
            ftype = ftype.get_array_element_type()
        if ftype.kind in (
            TypeKind.INCOMPLETEARRAY,
            TypeKind.DEPENDENTSIZEDARRAY,
            TypeKind.VARIABLEARRAY,
        ):
            raise UnsupportedTypeError("unsupported array field")
        try:
            spelled = self._type(ftype)
        except UnsupportedTypeError:
            fp = self._declarator(
                ftype, declared_name(cursor.spelling), source_cursor=cursor
            )
            if fp is None or dims:
                raise
            cls.fields.append(
                ir.Field(type="", name=cursor.spelling, raw=fp)
            )
            return
        cls.fields.append(
            ir.Field(
                type=spelled,
                name=cursor.spelling,
                array_dims=dims,
            )
        )

    def _flatten_anonymous(self, cursor, cls: ir.Class) -> None:
        """Flatten fields of an anonymous union/struct into the parent.

        Records that type a named field at THIS level are not flattened
        (their members are only reachable through the field name in C++).
        """
        field_type_hashes = {
            ch.type.get_declaration().hash
            for ch in cursor.get_children()
            if ch.kind == CursorKind.FIELD_DECL
        }
        for child in cursor.get_children():
            if child.kind == CursorKind.FIELD_DECL:
                try:
                    self._lower_field(child, cls)
                except UnsupportedTypeError as err:
                    self.module.warnings.append(
                        f"{cls.name}.{child.spelling}: skipped ({err})"
                    )
            elif child.kind in (CursorKind.UNION_DECL, CursorKind.STRUCT_DECL):
                if not child.is_anonymous():
                    continue
                if child.hash in field_type_hashes:
                    self.module.warnings.append(
                        f"{cls.name}: skipped unnamed record typing a named "
                        "field (not declarable in Cython)"
                    )
                    continue
                self._flatten_anonymous(child, cls)

    def _lower_method(self, cursor) -> Optional[ir.Method]:
        name = cursor.spelling
        if name.startswith("operator"):
            if name not in _SUPPORTED_OPERATORS:
                raise _SkipEntity(f"operator {name!r} not declarable in Cython")
            is_operator = True
        else:
            is_operator = False
        if self._is_deleted(cursor):
            return None
        return ir.Method(
            name=name,
            return_type=self._type(cursor.result_type),
            params=self._lower_params(cursor),
            is_static=cursor.is_static_method(),
            is_const=cursor.is_const_method(),
            is_operator=is_operator,
        )

    def _lower_conversion(self, cursor) -> ir.Method:
        """``operator bool()`` is the one conversion Cython can declare."""
        if cursor.result_type.spelling not in ("bool", "_Bool"):
            raise _SkipEntity(
                f"conversion operator {cursor.spelling!r} "
                "(only operator bool() is declarable in Cython)"
            )
        return ir.Method(
            name="operator bool",
            return_type=self.mapper.cython_type("bool"),
            params=[],
            is_const=cursor.is_const_method(),
            is_operator=True,
        )

    def _lower_constructor(self, cursor) -> Optional[ir.Constructor]:
        if self._is_deleted(cursor):
            return None
        if cursor.is_move_constructor():
            return None
        if cursor.type.is_function_variadic():
            return None
        return ir.Constructor(params=self._lower_params(cursor))

    @staticmethod
    def _check_operator(name: str) -> None:
        if (re.match(r"operator\W", name)
                and name not in _SUPPORTED_OPERATORS):
            raise _SkipEntity(f"operator {name!r} not declarable in Cython")

    def _lower_function(self, cursor) -> ir.Function:
        self._check_operator(cursor.spelling)
        return ir.Function(
            name=cursor.spelling,
            return_type=self._type(cursor.result_type),
            params=self._lower_params(cursor),
        )

    def _function_template_params(self, cursor):
        """Collect template parameter names and the scope set for a
        FUNCTION_TEMPLATE cursor; raises _SkipEntity for the shapes Cython
        cannot declare (packs, template template params).

        Cython takes ``=*`` on a class only.  A trailing parameter with a
        default that the signature does not use (``enable_if``) is left out,
        so that C++ fills it in; ``f[T, U]`` would ask every caller for a U."""
        tparams: List[str] = []
        needed = 0
        scope: Set[str] = set()
        for child in cursor.get_children():
            kind = child.kind
            if kind in (
                CursorKind.TEMPLATE_TYPE_PARAMETER,
                CursorKind.TEMPLATE_NON_TYPE_PARAMETER,
            ):
                if any(t.spelling == "..." for t in child.get_tokens()):
                    raise _SkipEntity(
                        f"variadic function template {cursor.spelling!r} "
                        "(parameter packs not declarable in Cython)"
                    )
                param = child.spelling or f"Unnamed{len(tparams)}"
                scope.add(param)
                tparams.append(param)
                if (not any(t.spelling == "=" for t in child.get_tokens())
                        or self._signature_uses(cursor, child.spelling)):
                    needed = len(tparams)
            elif kind == CursorKind.TEMPLATE_TEMPLATE_PARAMETER:
                raise _SkipEntity(
                    f"function template {cursor.spelling!r} uses a template "
                    "template parameter (not declarable in Cython)"
                )
        return tparams[:needed], scope

    @staticmethod
    def _signature_uses(cursor, name: str) -> bool:
        if not name:
            return False
        types = [cursor.result_type] + [
            c.type for c in cursor.get_children()
            if c.kind == CursorKind.PARM_DECL
        ]
        return any(re.search(rf"\b{re.escape(name)}\b", t.spelling)
                   for t in types)

    def _lower_function_template(self, cursor) -> ir.Function:
        """Free function templates: ``T clamp[T](T v, T lo, T hi)``."""
        self._check_operator(cursor.spelling)
        tparams, scope = self._function_template_params(cursor)
        self.mapper.push_scope(scope)
        try:
            return ir.Function(
                name=cursor.spelling,
                return_type=self._type(cursor.result_type),
                params=self._lower_params(cursor),
                template_params=tparams,
            )
        finally:
            self.mapper.pop_scope()

    def _lower_method_template(self, cursor) -> ir.Method:
        """Member function templates: ``T& at[T](size_t i)`` — declarable
        AND callable (``blob.at[int](0)``), verified against the real cython
        compiler; the earlier skip claimed otherwise."""
        name = cursor.spelling
        if name.startswith("operator"):
            raise _SkipEntity(
                f"operator template {name!r} (not declarable in Cython)"
            )
        parent = cursor.semantic_parent
        # libclang spells it `Wrap<T>` when the class is a template itself.
        if parent is not None and name.split("<")[0] == parent.spelling:
            # A constructor template is also a FUNCTION_TEMPLATE cursor;
            # `Wrap[U](const U&)` is a cython syntax error (compiler-verified),
            # and lowering it as a method emitted a nonexistent
            # `void Wrap(...)` silently.
            raise _SkipEntity(
                f"constructor template {name!r} (not declarable in Cython)"
            )
        tparams, scope = self._function_template_params(cursor)
        # libclang's CXXMethod predicates return False on a FUNCTION_TEMPLATE
        # cursor, so read constness from the declaration tokens: a `const`
        # after the LAST closing paren is the method qualifier. The same goes
        # for `static`, in front of the name.
        tokens = [t.spelling for t in cursor.get_tokens()]
        last_paren = max(
            (i for i, t in enumerate(tokens) if t == ")"), default=-1
        )
        is_const = last_paren >= 0 and "const" in tokens[last_paren + 1:]
        is_static = name in tokens and "static" in tokens[:tokens.index(name)]
        self.mapper.push_scope(scope)
        try:
            return ir.Method(
                name=name,
                return_type=self._type(cursor.result_type),
                params=self._lower_params(cursor),
                is_static=is_static,
                is_const=is_const,
                is_operator=False,
                template_params=tparams,
            )
        finally:
            self.mapper.pop_scope()

    def _lower_params(self, cursor) -> List[ir.Param]:
        params = []
        args = list(cursor.get_arguments())
        if not args:
            # FUNCTION_TEMPLATE cursors expose no arguments(); their
            # parameters are PARM_DECL children.
            args = [
                c for c in cursor.get_children()
                if c.kind == CursorKind.PARM_DECL
            ]
        for i, arg in enumerate(args):
            # A real default argument introduces a top-level '=' token in the
            # parameter declaration.  Expression *children* alone are not
            # evidence: array dimensions (float mat[16]) and non-type
            # template arguments (Histogram<32>) also appear as expression
            # children and must not fabricate overloads.
            has_default = any(
                tok.spelling == "=" for tok in arg.get_tokens()
            )
            atype = arg.type
            name = arg.spelling or ""
            dims: List[str] = []
            if atype.kind == TypeKind.INCOMPLETEARRAY:
                dims.append("")
                atype = atype.get_array_element_type()
            while atype.kind == TypeKind.CONSTANTARRAY:
                dims.append(str(atype.get_array_size()))
                atype = atype.get_array_element_type()
            try:
                spelled = self._type(atype)
            except UnsupportedTypeError:
                fp = self._declarator(
                    atype, safe_name(name) or f"arg{i}", source_cursor=arg
                )
                if fp is None or dims:
                    raise
                params.append(
                    ir.Param(type="", name=name, raw=fp,
                             has_default=has_default)
                )
                continue
            if len(dims) == 1 and dims[0] != "":
                # 1-D arrays decay to a pointer (semantically identical).
                spelled += "*"
                dims = []
            elif dims and not name:
                # Multi-dim arrays keep their dims and need a declarator name.
                name = f"arg{i}"
            params.append(
                ir.Param(
                    type=spelled,
                    name=name,
                    has_default=has_default,
                    array_dims=dims,
                )
            )
        if (cursor.type.kind == TypeKind.FUNCTIONPROTO
                and cursor.type.is_function_variadic()):
            # C varargs: Cython supports a trailing `...`.
            params.append(ir.Param(type="..."))
        return params

    def _lower_enum(self, cursor, register: bool = True) -> ir.Enum:
        # Anonymous enums must not leak libclang's "(unnamed enum at ...)"
        # placeholder; an empty name renders as `cdef enum:` / `enum:`.
        name = cursor.spelling
        if cursor.is_anonymous() or name.startswith("("):
            name = ""
        elif register:
            self.declared.add(name)
        enum = ir.Enum(
            name=name,
            is_scoped=getattr(cursor, "is_scoped_enum", lambda: False)(),
            typedef_name=_named_by_typedef(cursor),
        )
        for child in cursor.get_children():
            if child.kind == CursorKind.ENUM_CONSTANT_DECL:
                if is_reserved(child.spelling) and (
                    enum.is_scoped or self._template_depth
                ):
                    # Cython ignores a quoted name inside an enum class, and
                    # a template's enumerator has no one qualified name.
                    self.module.warnings.append(
                        f"{name or 'enum'}.{child.spelling}: skipped "
                        "(reserved in Cython, and it cannot be renamed here)"
                    )
                    continue
                if self._template_depth:
                    # libclang evaluates nothing inside a template: it
                    # answers 0 for every enumerator.  Keep a literal and
                    # leave the rest to the C++ compiler.
                    tokens = [t.spelling for t in child.get_tokens()]
                    value = (
                        _simple_int(tokens[2:])
                        if tokens[1:2] == ["="] else None
                    )
                else:
                    value = str(child.enum_value)
                enum.items.append(
                    ir.EnumItem(name=child.spelling, value=value)
                )
        return enum

    def _lower_typedef(self, cursor):
        name = cursor.spelling
        self._check_type_name(name)
        ut = cursor.underlying_typedef_type

        # `typedef struct {...} Name;` / `typedef enum {...} Name;` — the C
        # idiom: name the anonymous definition after the typedef.
        decl = ut.get_declaration()
        if (
            decl is not None
            and decl.kind in (
                CursorKind.STRUCT_DECL,
                CursorKind.UNION_DECL,
                CursorKind.ENUM_DECL,
                CursorKind.CLASS_DECL,
            )
            and decl.is_definition()
            and decl.is_anonymous()
            and self._in_main_file(decl)
        ):
            if decl.kind == CursorKind.ENUM_DECL:
                entity = self._lower_enum(decl, register=False)
            elif decl.kind == CursorKind.UNION_DECL:
                entity = self._lower_union(decl, register=False)
            else:
                entity = self._lower_class(decl, template=False)
            entity.name = name
            entity.typedef_name = True
            self.declared.add(name)
            return entity

        element, dims = self._array_dims(ut)
        if dims:
            # `typedef int mat[2][3];`
            raw = f"{self._type(element)} {name}" + "".join(
                f"[{d}]" for d in dims)
            self.declared.add(name)
            return ir.Typedef(name=name, underlying="", raw=raw)

        try:
            underlying = self._type_or_function(ut)
        except UnsupportedTypeError:
            fp = self._declarator(ut, name, source_cursor=cursor)
            if fp is None:
                raise
            self.declared.add(name)
            return ir.Typedef(name=name, underlying="", raw=fp)

        if underlying == name:
            # `typedef struct Foo Foo;` — the name is already declared;
            # Cython would reject the self-referential ctypedef.
            return None
        self.declared.add(name)
        return ir.Typedef(name=name, underlying=underlying)

    def _declarator(
        self, t, name: str, source_cursor=None
    ) -> Optional[str]:
        """Render a type that is written around the name as a Cython
        declarator, or None when *t* is not one: a function (pointer),
        ``int (*name)(int a, ...)``, or a pointer or reference to an array,
        ``const float (*name)[3]``.

        Parameter names are recovered from *source_cursor*'s PARM_DECL
        children when available (types alone carry no names).
        """
        if t.kind in (TypeKind.POINTER, TypeKind.LVALUEREFERENCE):
            element, dims = self._array_dims(t.get_pointee())
            if dims:
                mark = "*" if t.kind == TypeKind.POINTER else "&"
                return f"{self._type(element)} ({mark}{name})" + "".join(
                    f"[{d}]" for d in dims)
        # Prefer the sugared type so parameter types keep their declared
        # names (item_id, not unsigned int); fall back to canonical when the
        # sugar hides the function shape behind another alias.
        probe = t
        if probe.kind not in (
            TypeKind.POINTER,
            TypeKind.FUNCTIONPROTO,
            TypeKind.FUNCTIONNOPROTO,
        ):
            probe = t.get_canonical()
        pointer = False
        if probe.kind == TypeKind.POINTER:
            pointee = probe.get_pointee()
            if pointee.kind not in (
                TypeKind.FUNCTIONPROTO,
                TypeKind.FUNCTIONNOPROTO,
            ):
                return None
            fn = pointee
            pointer = True
        elif probe.kind in (
            TypeKind.FUNCTIONPROTO,
            TypeKind.FUNCTIONNOPROTO,
        ):
            fn = probe
        else:
            return None
        ret = self._type(fn.get_result())
        param_names: List[str] = []
        if source_cursor is not None:
            param_names = [
                c.spelling
                for c in source_cursor.get_children()
                if c.kind == CursorKind.PARM_DECL
            ]
        args = []
        if fn.kind == TypeKind.FUNCTIONPROTO:
            for j, at in enumerate(fn.argument_types()):
                pname = param_names[j] if j < len(param_names) else ""
                args.append(self._pointer_argument(at, safe_name(pname), j))
            if fn.is_function_variadic():
                args.append("...")
        declarator = f"(*{name})" if pointer else name
        return f"{ret} {declarator}({', '.join(args)})"

    def _pointer_argument(self, t, name: str, index: int) -> str:
        """One parameter of a function pointer's type."""
        element, dims = self._array_dims(t)
        if len(dims) == 1:
            # libclang keeps the array as written; it is passed as a pointer.
            return f"{self._type(element)}* {name}".strip()
        if dims:
            return f"{self._type(element)} {name or f'arg{index}'}" + "".join(
                f"[{d}]" for d in dims)
        try:
            return f"{self._type(t)} {name}".strip()
        except UnsupportedTypeError:
            raw = self._declarator(t, name or f"arg{index}")
            if raw is None:
                raise
            return raw

    # ------------------------------------------------------------- helpers
    def _type(self, t) -> str:
        """Translate a clang Type, falling back to its canonical spelling.

        The sugared spelling is preferred (it keeps declared typedef names),
        but when it references something this pxd does not declare — e.g. a
        typedef living in an included header — the canonical spelling often
        resolves to declarable types (``uindex_t`` -> ``unsigned int``,
        ``Indices`` -> ``std::vector<int, ...>`` -> ``vector[int]``).
        """
        try:
            return self.mapper.cython_type(t.spelling)
        except UnsupportedTypeError as first_err:
            canonical = t.get_canonical()
            if canonical.spelling != t.spelling:
                try:
                    return self.mapper.cython_type(canonical.spelling)
                except UnsupportedTypeError:
                    raise first_err from None
            raise

    def _in_main_file(self, cursor) -> bool:
        loc = cursor.location
        if loc.file is None:
            return False
        return os.path.realpath(loc.file.name) == self.main_file

    def _namespace_selected(self, namespace: str) -> bool:
        """Strict namespace filter: when a list is configured, only those
        namespaces are exported (add "" to the list for the global one)."""
        if not self.options.namespaces:
            return True
        return namespace in self.options.namespaces

    def _name_selected(self, name: str) -> bool:
        if name in self.options.exclude_names:
            return False
        if self.options.include_names:
            return name in self.options.include_names
        return True

    def _add(self, namespace: str, entity) -> None:
        if entity is None:
            return
        self.module.block_for(namespace).entities.append(entity)

    @staticmethod
    def _is_public(cursor) -> bool:
        access = cursor.access_specifier
        if access == AccessSpecifier.INVALID:
            return True
        return access == AccessSpecifier.PUBLIC

    @staticmethod
    def _is_deleted(cursor) -> bool:
        checker = getattr(cursor, "is_deleted_method", None)
        if checker is not None:
            try:
                return bool(checker())
            except Exception:
                return False
        return False
