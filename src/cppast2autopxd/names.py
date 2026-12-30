"""C++ names that Cython cannot use as they are.

``int pass;`` and ``void import(int);`` are ordinary C++, and a syntax
error in a pxd.  Such a name is declared under another one together with
the C++ name it stands for: ``int pass_ "pass"``.  Renaming alone would
satisfy cython and then name a member that does not exist.
"""

from __future__ import annotations

import keyword

#: Python's keywords plus the words Cython's own scanner reserves.
RESERVED = frozenset(keyword.kwlist) | {
    "include", "ctypedef", "cdef", "cpdef", "cimport",
    "DEF", "IF", "ELIF", "ELSE",
}


#: Words Cython reads as something else where a type is expected, though a
#: function or a member may have them as its name.
RESERVED_AS_TYPE = RESERVED | {
    "object", "api", "readonly", "packed", "nogil", "fused", "cppclass",
}


def is_reserved(name: str) -> bool:
    return name in RESERVED


def is_reserved_type(name: str) -> bool:
    return name in RESERVED_AS_TYPE


def safe_name(name: str) -> str:
    """*name*, or *name* with a ``_`` suffix when it is reserved."""
    return name + "_" if is_reserved(name) else name


def declared_name(name: str, scope: str = "") -> str:
    """The declarator for *name*: ``pass`` -> ``pass_ "pass"``.

    *scope* is the C++ scope to spell out.  Cython qualifies a class
    member through its object, so members need none; it writes the quoted
    name of anything else verbatim, so functions, variables and unscoped
    enumerators need ``raise_ "ns::raise"``.
    """
    if not is_reserved(name):
        return name
    qualified = f"{scope}::{name}" if scope else name
    return f'{safe_name(name)} "{qualified}"'
