"""``typename X::Y`` inside templates: written where Cython has a form for
it, skipped where it has none, and never guessed.

A wrong form can pass cython and fail in the C++ compiler, so the wrapper
goes through both.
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

HEADER = INPUT + "/dependent_names.h"

WRAPPER = """\
# distutils: language = c++
from dependent_names cimport Outer, Vec, make

def use():
    cdef Outer[int] o
    cdef Outer[int].In i = o.own()
    cdef Vec[int].Item item = o.item()
    i = make(o)
    i.q = o.kind()
    i.q = o.own_kind()
    i.deep = o.twice(i.deep)
    i.deep = o.field
    i.deep = o.list()[0]
    i.deep = i.copy()
    return item.v + o.value() + o.count() + (o.pointer().v == NULL)
"""


@pytest.fixture(scope="module", params=["libclang", "cppast"])
def text(request):
    if request.param == "libclang":
        return generate_pxd(HEADER).text
    return generate_pxd_cppast(HEADER, tool=_tool()).text


def test_types(text):
    declared = "\n".join(
        line for line in text.splitlines() if not line.lstrip().startswith("#"))
    for want in ("In.Q kind()", "In.Deep twice(const In.Deep& x)",
                 "In.Q own_kind()", "In.Num count()",
                 "vector[In.Deep] list()", "In.Deep field",
                 "Vec[T].Item item()", "Vec[T].value value()",
                 "Outer[T].In make[T](const Outer[T]& o)"):
        assert f" {want}" in declared, want
    assert "typename" not in declared
    # a typedef or a parameter as the outer name, a private class, two levels
    for name in ("through_typedef", "of_parameter", "hidden", "hidden2",
                 "two_levels"):
        assert f" {name}(" not in declared, name


def test_wrapper_compiles(tmp_path, text):
    (tmp_path / "dependent_names.pxd").write_text(text)
    pyx = tmp_path / "use_dependent_names.pyx"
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
         str(tmp_path / "use_dependent_names.cpp")],
        capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr
