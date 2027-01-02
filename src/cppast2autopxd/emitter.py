"""IR -> Cython ``.pxd`` text emitter."""

from __future__ import annotations

import re
from dataclasses import dataclass
from typing import List, Optional, Set

from . import ir
from .names import declared_name, safe_name

_INDENT = "    "


@dataclass
class EmitOptions:
    """Options controlling pxd rendering."""

    # Add `nogil` to every extern block (methods stay callable without the GIL).
    nogil: bool = True
    # Add `except +` to functions/methods/constructors so C++ exceptions
    # propagate as Python exceptions instead of terminating the process.
    except_plus: bool = True
    # C++ mode: emit the `# distutils: language = c++` header. False for
    # plain C headers.
    cplus: bool = True
    # Extra verbatim cimport lines (from user config).
    extra_cimports: List[str] = None
    # Banner comment; set to "" to disable.
    banner: str = ""

    def __post_init__(self):
        if self.extra_cimports is None:
            self.extra_cimports = []


def emit_module(
    module: ir.Module, cimports: Set[str], options: EmitOptions
) -> str:
    """Render a :class:`ir.Module` (plus collected cimports) as pxd text."""
    out: List[str] = []
    if options.banner:
        for line in options.banner.splitlines():
            out.append(f"# {line}".rstrip())
        out.append("")
    if options.cplus:
        out.append("# distutils: language = c++")
        out.append("")

    all_cimports = sorted(set(cimports) | set(options.extra_cimports))
    if all_cimports:
        out.extend(all_cimports)
        out.append("")
    if not options.cplus and "from libcpp cimport bool" in all_cimports:
        # Cython writes `bool` into the C, where it is a macro (a header that
        # says _Bool need not include it).
        out.extend(['cdef extern from "<stdbool.h>":', "    pass", ""])

    unused = _unused_forwards(module, options)
    for block in module.blocks:
        entities = [e for e in block.entities if id(e) not in unused]
        if not entities:
            continue
        out.extend(_emit_block(
            module.extern_from,
            ir.NamespaceBlock(block.namespace, entities), options,
        ))
        out.append("")

    text = "\n".join(out).rstrip() + "\n"
    return text


def _unused_forwards(module: ir.Module, options: EmitOptions) -> Set[int]:
    """ids of the forward declarations nothing needs: no declaration
    between them and the definition mentions the name."""
    return _unused_in(
        [(b.namespace, e) for b in module.blocks for e in b.entities], options)


def _unused_in(order, options: EmitOptions) -> Set[int]:
    unused: Set[int] = set()
    for i, (_, forward) in enumerate(order):
        if not isinstance(forward, ir.Forward):
            continue
        word = re.compile(rf"\b{re.escape(forward.name)}\b")
        used = False
        for namespace, entity in order[i + 1:]:
            if entity is forward.definition:
                break
            if isinstance(entity, ir.Forward):
                continue
            if any(map(word.search, _emit_entity(entity, options, namespace))):
                used = True
                break
        if not used:
            unused.add(id(forward))
    return unused


def _emit_block(
    extern_from: str, block: ir.NamespaceBlock, options: EmitOptions
) -> List[str]:
    header = f'cdef extern from "{extern_from}"'
    if block.namespace:
        header += f' namespace "{block.namespace}"'
    if options.nogil:
        header += " nogil"
    header += ":"
    lines = [header]
    for i, entity in enumerate(block.entities):
        if i:
            lines.append("")
        lines.extend(_emit_entity(entity, options, block.namespace))
    return lines


def _emit_entity(entity, options: EmitOptions, scope: str) -> List[str]:
    if isinstance(entity, ir.Forward):
        return [f"{_INDENT}cdef {_record_keyword(entity.definition)} "
                f"{entity.name}"]
    if isinstance(entity, ir.Class):
        return _emit_class(entity, options, indent=1, scope=scope)
    if isinstance(entity, ir.Enum):
        return _emit_enum(entity, indent=1, scope=scope)
    if isinstance(entity, ir.Typedef):
        if entity.raw:
            return [f"{_INDENT}ctypedef {entity.raw}"]
        return [f"{_INDENT}ctypedef {entity.underlying} {entity.name}"]
    if isinstance(entity, ir.Function):
        name = declared_name(entity.name, scope)
        if entity.template_params:
            name += "[" + ", ".join(entity.template_params) + "]"
        return [
            _INDENT + sig
            for sig in _signatures(entity.return_type, name,
                                   entity.params, options)
        ]
    if isinstance(entity, ir.Variable):
        if entity.raw:
            return [_INDENT + entity.raw]
        dims = "".join(f"[{d}]" for d in entity.array_dims)
        name = declared_name(entity.name, scope)
        return [f"{_INDENT}{entity.type} {name}{dims}"]
    raise TypeError(f"cannot emit {entity!r}")


def _record_keyword(cls: Optional[ir.Class]) -> str:
    if cls is not None and cls.is_union:
        return "union"
    if cls is not None and cls.is_pod_struct and not cls.bases:
        return "struct"
    return "cppclass"


def _emit_class(
    cls: ir.Class, options: EmitOptions, indent: int, scope: str
) -> List[str]:
    # `cdef` only introduces TOP-LEVEL declarations inside the extern block;
    # nested declarations (indent > 1) must omit it or Cython errors out.
    top = indent == 1
    cdef = "cdef " if top else ""
    if top and cls.typedef_name and _record_keyword(cls) != "cppclass":
        cdef = "ctypedef "
    pad = _INDENT * indent
    body_pad = _INDENT * (indent + 1)
    lines: List[str] = []

    name = cls.name
    if cls.template_params:
        name += "[" + ", ".join(cls.template_params) + "]"
    bases = f"({', '.join(cls.bases)})" if cls.bases else ""

    if cls.is_union:
        lines.append(f"{pad}{cdef}union {name}:")
        if not cls.fields:
            lines.append(f"{body_pad}pass")
        for f in cls.fields:
            lines.append(body_pad + _field_decl(f))
        return lines

    if _record_keyword(cls) == "struct":
        lines.append(f"{pad}{cdef}struct {name}:")
        if not cls.fields:
            lines.append(f"{body_pad}pass")
        for f in cls.fields:
            lines.append(body_pad + _field_decl(f))
        return lines

    lines.append(f"{pad}{cdef}cppclass {name}{bases}:")
    body: List[str] = []
    inner = f"{scope}::{cls.name}" if scope else cls.name

    # Declare-before-use order: nested types first, then the typedefs that
    # commonly alias them, then constructors/fields/methods.  (C++ allows
    # members to reference types declared later in the class; Cython does
    # not, so kind-ordering is safer than source order.)
    for enum in cls.enums:
        body.extend(_emit_enum(enum, indent + 1, inner))
    unused = _unused_in([(inner, n) for n in cls.nested_classes], options)
    for nested in cls.nested_classes:
        if id(nested) in unused:
            continue
        if isinstance(nested, ir.Forward):
            body.append(f"{body_pad}{_record_keyword(nested.definition)} "
                        f"{nested.name}")
            continue
        body.extend(_emit_class(nested, options, indent + 1, inner))
    for td in cls.typedefs:
        if td.raw:
            body.append(f"{body_pad}ctypedef {td.raw}")
        else:
            body.append(f"{body_pad}ctypedef {td.underlying} {td.name}")
    for ctor in cls.constructors:
        for sig in _signatures("", cls.name, ctor.params, options):
            body.append(body_pad + sig)
    # `DepthMap& DepthMap();` hides the type from what follows it.
    types = set(re.findall(r"\w+", " ".join(
        [f"{f.type} {f.raw}" for f in cls.fields]
        + [m.return_type for m in cls.methods]
        + [f"{p.type} {p.raw}" for m in cls.methods for p in m.params])))
    for f in sorted(cls.fields, key=lambda f: f.name in types):
        body.append(body_pad + _field_decl(f))
    for m in sorted(cls.methods, key=lambda m: m.name in types):
        name = declared_name(m.name)
        if m.template_params:
            name += "[" + ", ".join(m.template_params) + "]"
        for sig in _signatures(m.return_type, name, m.params, options,
                               is_const=m.is_const):
            if m.is_static:
                body.append(f"{body_pad}@staticmethod")
            body.append(body_pad + sig)

    if not body:
        body.append(f"{body_pad}pass")
    lines.extend(body)
    return lines


def _emit_enum(enum: ir.Enum, indent: int, scope: str) -> List[str]:
    top = indent == 1
    pad = _INDENT * indent
    body_pad = _INDENT * (indent + 1)
    kw = "enum class" if enum.is_scoped else "enum"
    if top:
        kw = ("ctypedef " if enum.typedef_name else "cdef ") + kw
    name = f" {enum.name}" if enum.name else ""
    lines = [f"{pad}{kw}{name}:"]
    if not enum.items:
        lines.append(f"{body_pad}pass")
    for item in enum.items:
        name = declared_name(item.name, scope)
        if item.value is not None:
            lines.append(f"{body_pad}{name} = {item.value}")
        else:
            lines.append(f"{body_pad}{name}")
    return lines


def _field_decl(f: ir.Field) -> str:
    if f.raw:
        return f.raw
    dims = "".join(f"[{d}]" for d in f.array_dims)
    return f"{f.type} {declared_name(f.name)}{dims}"


def _signatures(
    return_type: str,
    name: str,
    params: List[ir.Param],
    options: EmitOptions,
    is_const: bool = False,
) -> List[str]:
    """Render one C++ signature as one or more Cython declarations.

    C++ default arguments have no direct pxd syntax (`=*` is reserved for
    template parameter defaults), so a signature with trailing defaults is
    expanded into overloads with the defaulted parameters dropped - the same
    convention Cython's own libcpp declarations use.
    """
    first_default = len(params)
    for i, p in enumerate(params):
        if p.has_default:
            first_default = i
            break

    variants = []
    for count in range(first_default, len(params) + 1):
        variants.append(_one_signature(
            return_type, name, params[:count], options, is_const
        ))
    return variants


def _one_signature(
    return_type: str,
    name: str,
    params: List[ir.Param],
    options: EmitOptions,
    is_const: bool,
) -> str:
    rendered = []
    for p in params:
        if p.raw:
            rendered.append(p.raw)
            continue
        if p.type == "...":
            rendered.append("...")
            continue
        part = p.type
        if p.name:
            # Parameter names in extern declarations are documentation
            # only, but Cython still parses them: Python keywords (legal
            # C++ names like `from`) must be renamed.
            part += f" {safe_name(p.name)}"
        part += "".join(f"[{d}]" for d in p.array_dims)
        rendered.append(part)
    sig = f"{name}({', '.join(rendered)})"
    if return_type:
        sig = f"{return_type} {sig}"
    # Cython's grammar rejects `const` combined with `except +` (in either
    # order), so exception propagation wins; the const qualifier is only
    # emitted when except+ is disabled.
    if options.except_plus and not _returns_mutable_reference(return_type):
        sig += " except +"
    elif is_const:
        sig += " const"
    return sig


def _returns_mutable_reference(return_type: str) -> bool:
    """True for non-const lvalue-reference returns (``T&``).

    Such accessors (operator[], front, back, at, ...) must NOT carry
    ``except +``: Cython's try/catch wrapping stores the call result in a
    BY-VALUE temporary, so ``&cloud[i]`` would silently point at a copy and
    writes through it would be lost.  This matches Cython's own libcpp
    declarations (``T& operator[](size_type)`` has no ``except +``).  The
    trade-off: a C++ exception thrown by such a method terminates instead of
    propagating - bounds-check in the wrapper layer.
    """
    return (
        return_type.endswith("&")
        and not return_type.startswith("const ")
    )
