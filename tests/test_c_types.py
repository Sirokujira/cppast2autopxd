"""C types that cython accepts and the C compiler, or memory, does not."""

import pathlib
import shutil
import subprocess
import sys
import sysconfig

import pytest

from cppast2autopxd import generate_pxd

HEADER = """\
#include <stddef.h>
#define KEPT 1
#define GONE 2
#define TWICE 3
#undef TWICE
#define TWICE 4
#undef GONE
#define STAYS 5
#ifdef NOT_DEFINED
#undef STAYS
#endif

struct flags { _Bool on; _Bool many[3]; };
static inline void set(_Bool *p) { *p = 1; }
static inline _Bool both(_Bool a, const _Bool *b) { return a && *b; }

wchar_t *wmemcpy(wchar_t *to, const wchar_t *from, size_t n);
"""

WRAPPER = """\
from c_types cimport *
from libcpp cimport bool

def use():
    cdef flags f
    cdef bool b = False
    set(&b)
    set(&f.on)
    set(f.many)
    return both(f.on, &b), KEPT + TWICE
"""


@pytest.fixture
def text(tmp_path):
    header = tmp_path / "c_types.h"
    header.write_text(HEADER)
    result = generate_pxd(str(header), language="c")
    assert any("GONE" in w for w in result.warnings)
    (tmp_path / "c_types.pxd").write_text(result.text)
    return result.text


def test_bool_is_one_byte(text):
    # bint is an int: `bint*` writes four bytes into one
    assert "bint " not in text.replace("*", " ")
    assert "void set(bool* p)" in text


def test_builtin_function_keeps_its_type(text):
    assert "wchar_t* wmemcpy(" in text


def test_undefined_macro_is_no_constant(text):
    assert "KEPT = 1" in text and "TWICE = 4" in text and "STAYS = 5" in text
    assert "GONE" not in text and "TWICE = 3" not in text


def test_c_compiles(tmp_path, text):
    pyx = tmp_path / "use_c_types.pyx"
    pyx.write_text(WRAPPER)
    proc = subprocess.run(
        [sys.executable, "-m", "cython", "-3", str(pyx)],
        capture_output=True, text=True, cwd=tmp_path)
    assert proc.returncode == 0, proc.stderr

    compiler = shutil.which("gcc") or shutil.which("clang")
    include = sysconfig.get_paths()["include"]
    if compiler is None or sys.platform == "win32":
        pytest.skip("no gcc or clang")
    if not (pathlib.Path(include) / "Python.h").exists():
        pytest.skip("Python.h not found")
    proc = subprocess.run(
        [compiler, "-Werror=incompatible-pointer-types", "-fsyntax-only",
         f"-I{include}", "-I.", "use_c_types.c"],
        capture_output=True, text=True, cwd=tmp_path)
    assert proc.returncode == 0, proc.stderr
