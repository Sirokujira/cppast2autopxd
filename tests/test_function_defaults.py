"""Function templates with default arguments, and ``@staticmethod``.

Both failed where the declaration after them was read: cython rejects
``f[T, U=*]``, and a decorator left behind by a skipped method makes the
next method static.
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

HEADER = INPUT + "/function_defaults.h"

WRAPPER = """\
# distutils: language = c++
from function_defaults cimport *

def use(int i):
    cdef Reader r
    cdef double d = convert[int, double](i)
    return (whole(i) + same(i) + named(i) + times[int](i) + constant()
            + d + r.size() + Reader.count() + Reader.make(i) + r.scaled(i))
"""


@pytest.fixture(scope="module", params=["libclang", "cppast"])
def text(request):
    if request.param == "libclang":
        return generate_pxd(HEADER).text
    return generate_pxd_cppast(HEADER, tool=_tool()).text


def test_declarations(text):
    declared = [line.strip() for line in text.splitlines()
                if not line.lstrip().startswith("#")]
    flat = "\n".join(declared)
    for want in ("bool whole[T](", "T same[T](", "T named[T](", "T times[T](",
                 "int constant()", "U convert[T, U](", "T make[T](",
                 "T scaled[T]("):
        assert want in flat, want
    assert "=*" not in flat and "Unnamed" not in flat
    static = {declared[i + 1].split("(")[0].split()[-1]
              for i, line in enumerate(declared) if line == "@staticmethod"}
    assert static == {"count", "make[T]"}


def test_wrapper_compiles(tmp_path, text):
    (tmp_path / "function_defaults.pxd").write_text(text)
    pyx = tmp_path / "use_function_defaults.pyx"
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
         str(tmp_path / "use_function_defaults.cpp")],
        capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr
