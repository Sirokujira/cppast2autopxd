"""``typedef struct {...} X;`` has no ``struct X``.

``cdef struct X:`` makes Cython write ``struct X`` into the C++, which cython
accepts and the C++ compiler does not; so this one runs both.
"""

import pathlib
import shutil
import subprocess
import sys
import sysconfig

import pytest

from cppast2autopxd import generate_pxd
from cppast2autopxd.cppast_backend import generate_pxd_cppast
from test_real_world import INPUT, _cythonize, _tool

HEADER = INPUT + "/typedef_named.h"

WRAPPER = """\
# distutils: language = c++
from typedef_named cimport *

def use():
    cdef Pair pair
    cdef Pair *p = &pair
    cdef Switch s = ON
    cdef Switch *sp = &s
    cdef Word w
    cdef Tagged t
    cdef Alias u
    cdef Plain x
    cdef Holder h
    cdef Size size
    cdef Scale scale = LARGE
    cdef Shape shape
    cdef Shape.Point *point = &shape.point
    cdef Shape.Kind kind = shape.kind
    h.first = p
    w.i = 1
    return sum(p, sp[0], w, &t, &u, &x) + area(size, scale) + point.x + kind + first(&h).a
"""


@pytest.fixture(scope="module", params=["libclang", "cppast"])
def text(request):
    if request.param == "libclang":
        return generate_pxd(HEADER).text
    return generate_pxd_cppast(HEADER, tool=_tool()).text


def test_keywords(text):
    for name in ("struct Pair:", "enum Switch:", "union Word:", "struct Holder:",
                 "struct Size:", "enum Scale:"):
        assert f"\n    ctypedef {name}" in text, name
    for name in ("struct Tagged:", "struct tagged_s:", "struct Plain:"):
        assert f"\n    cdef {name}" in text, name


def test_wrapper_compiles(tmp_path, text):
    (tmp_path / "typedef_named.pxd").write_text(text)
    pyx = tmp_path / "use_typedef_named.pyx"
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
