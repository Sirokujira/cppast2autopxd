"""Arrays as parameters, and pointers and references to arrays.

The const of an array's elements decides who may pass one, and cython takes
a declaration without it: only a call shows the difference.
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

HEADER = INPUT + "/array_declarators.h"

WRAPPER = """\
# distutils: language = c++
from array_declarators cimport *

cdef double norm(const double* v, int n) noexcept nogil:
    return v[0]

cdef float pick(const float (*v)[3], int i) noexcept nogil:
    return v[i][0]

def use(int i):
    cdef double[2] d
    cdef float[2][3] f
    cdef double[2][2] m
    cdef int[2] n
    cdef const char* names[2]
    cdef const double* cd = d
    cdef const float* cf = f[0]
    cdef const int* ci = n
    cdef const float (*cr)[3]
    cdef Uniforms u
    cdef Row r = f
    cdef Pick p = pick
    cr = f
    scale(d, d, cf)
    clear(f, 2)
    u.Set(cr, cf)
    u.table = f
    return (angle(cd) + pair(d) + trace(m) + total(2, ci) + rows(2, cr) + corner(r)
            + apply(norm, cd) + p(cr, i) + u.last + u.sizes[1]
            + u.table[1][2] + grid[1][1] + rowsOfGrid[1][0]
            + (hook == NULL) + (second(names) == NULL))
"""


@pytest.fixture(scope="module", params=["libclang", "cppast"])
def text(request):
    if request.param == "libclang":
        return generate_pxd(HEADER).text
    return generate_pxd_cppast(HEADER, tool=_tool()).text


def test_declarations(text):
    assert "skipped" not in text
    flat = text.replace("(* ", "(*").replace("(& ", "(&")
    for want in ("const float (*v)[3]", "float (*in_)[3]",
                 "const double (&p)[2]", "ctypedef float (*Row)[3]",
                 "ctypedef const double Fixed[3]", "float (*table)[3]",
                 "double (*rowsOfGrid)[2]", "int (*hook)(int)",
                 "const double m[2][2]", "const int lambda_[]"):
        assert want.replace(" ", "") in flat.replace(" ", ""), want
    assert "nullptr" not in text and "]=" not in flat


def test_wrapper_compiles(tmp_path, text):
    (tmp_path / "array_declarators.pxd").write_text(text)
    pyx = tmp_path / "use_array_declarators.pyx"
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
        [compiler, "-std=c++17", "-fsyntax-only", f"-I{INPUT}", f"-I{include}",
         str(tmp_path / "use_array_declarators.cpp")],
        capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr
