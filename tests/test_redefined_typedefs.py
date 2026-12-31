"""A typedef that a derived class redefines means another type there.

The pxd can only declare the base's, and used to give ``Derived::X`` that
type: cython accepts it, the C++ compiler does not; so this one runs both.
"""

import pathlib
import re
import shutil
import subprocess
import sys
import sysconfig

import pytest

from cppast2autopxd import generate_pxd
from cppast2autopxd.cppast_backend import generate_pxd_cppast
from test_real_world import INPUT, _cythonize, _tool

HEADER = INPUT + "/redefined_typedefs.h"

WRAPPER = """\
# distutils: language = c++
from redefined_typedefs cimport *

def use():
    cdef Mid m
    cdef Leaf f
    cdef Side s
    cdef TLeaf t
    cdef int *i = NULL
    cdef Base **b = mid(&m)
    cdef Base *p = f.get()
    cdef const Base *const *c = m.cbegin()
    cdef Side.Kind k = s.kind()
    cdef Pt **q = plain(&m)
    cdef char *const *n = NULL
    c = cmid(&m)
    p = leaf(&f)
    k = side(&s)
    i = t.both(i)
    cdef const char *const *r = names(n, q[0], i)
"""


@pytest.fixture(scope="module", params=["libclang", "cppast"])
def text(request):
    if request.param == "libclang":
        return generate_pxd(HEADER).text
    return generate_pxd_cppast(HEADER, tool=_tool()).text


def test_types(text):
    declared = re.sub(r" *([*&]) *", r"\1", "\n".join(
        line for line in text.splitlines() if not line.lstrip().startswith("#")))
    for line in ("Base**mid(", "const Base*const*cmid(", "Base*leaf(",
                 "Side.Kind side(", "Base*get(", "int*both(int*a)",
                 "Base.ChildType**plain("):
        assert f" {line}" in declared, line
    # The function pointer is written out (libclang) or left out (cppast),
    # but never the base's `int`.
    assert "Handler h" not in declared and "int h" not in declared


def test_wrapper_compiles(tmp_path, text):
    (tmp_path / "redefined_typedefs.pxd").write_text(text)
    pyx = tmp_path / "use_redefined_typedefs.pyx"
    pyx.write_text(WRAPPER)
    proc = _cythonize(tmp_path, pyx)
    assert proc.returncode == 0, proc.stderr

    compiler = shutil.which("g++") or shutil.which("clang++")
    if compiler is None or sys.platform == "win32":
        pytest.skip("no g++ or clang++")
    include = sysconfig.get_paths()["include"]
    if not (pathlib.Path(include) / "Python.h").exists():
        pytest.skip("Python.h not found")
    proc = subprocess.run(
        [compiler, "-std=c++17", "-fsyntax-only", f"-I{include}",
         f"-I{pathlib.Path(HEADER).resolve().parent}",
         str(pyx.with_suffix(".cpp"))],
        capture_output=True, text=True,
    )
    assert proc.returncode == 0, proc.stderr
