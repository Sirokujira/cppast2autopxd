"""Headers that take their types from other headers.

One declaration with a type the pxd does not know makes cython reject the
whole file, so it has to be left out and reported, by both backends.
"""

import re
import subprocess

import pytest

from cppast2autopxd import generate_pxd
from cppast2autopxd.cppast_backend import generate_pxd_cppast
from test_real_world import INPUT, _cythonize, _tool

HEADER = INPUT + "/undeclared_types.h"

WRAPPER = """\
# distutils: language = c++
from libc.stdio cimport FILE
from undeclared_types cimport *

def use():
    cdef Shelf[int] shelf
    cdef Shelf[int].Items items = shelf.items()
    cdef FileFactory factory
    cdef Registers registers
    registers.state = shelf.first(1)
    cdef samples_t samples = NULL
    print_ = labels(<FILE *> NULL)
    return factory.make() + items.size() + swap_bytes(1) + print_.size()
"""


@pytest.fixture(scope="module", params=["libclang", "cppast"])
def text(request):
    if request.param == "libclang":
        return generate_pxd(HEADER).text
    return generate_pxd_cppast(HEADER, tool=_tool()).text


def _declared(text):
    return "\n".join(line for line in text.splitlines()
                     if not line.lstrip().startswith("#"))


def test_wrapper_cythonizes(tmp_path, text):
    (tmp_path / "undeclared_types.pxd").write_text(text)
    pyx = tmp_path / "use_undeclared.pyx"
    pyx.write_text(WRAPPER)
    proc = _cythonize(tmp_path, pyx)
    assert proc.returncode == 0, proc.stderr


@pytest.mark.parametrize("name", [
    "price", "pay", "total", "Amount", "discount", "Money", "Included ",
    "included_function", "open_handle", "Grid3", "volatile", "Cache",
])
def test_not_declared(text, name):
    assert name not in _declared(text).replace("outer_function(Included ", "")


@pytest.mark.parametrize("line", [
    r"int items\(\)", r"ctypedef const double\* samples_t",
    r"ctypedef const char\* ?\(\*finder_t\)\(const char\*, void\*\)",
    r"const char\* library_version\(\)", r"int swap_bytes\(int value\)",
    r"vector\[pair\[int, string\]\] labels\(FILE\* log\)",
    r"void print\(FILE\*\)|void print_? \"(shop::)?print\"\(FILE\*\)",
    r"bool is_const\(\)", r"int bool_const\(const char\* name\)", r"int x_const",
    r"ctypedef int read_handler_t\(void\*", r"read_handler_t\* handler",
    r"ctypedef enum code_t:\n +CODE_ONE.*\n +CODE_TWO", r"code_t last_code\(\)",
    r"T first\(T fallback\)", r"int raw",
    r"cdef cppclass FileFactory\(Writer\.Factory\):",
])
def test_declared(text, line):
    assert re.search(line, _declared(text)), text


def test_no_static_method_at_file_level(text):
    assert "@staticmethod" not in text


@pytest.mark.parametrize("std", ["c++17", "c++20"])
def test_cppast_accepts_the_standard(tmp_path, std):
    proc = subprocess.run(
        [_tool(), "--output_dir", str(tmp_path), "--xml_dir", "", "--std", std, HEADER],
        capture_output=True, text=True, timeout=60)
    assert proc.returncode == 0, proc.stderr


def test_unfinished_declaration_ends(tmp_path):
    """pcl/geometry/boost.h, whose macro is not defined: the search for the
    semicolon ran past the end of the file, for ever."""
    header = tmp_path / "unfinished.h"
    header.write_text("int f();\nDEPRECATED_HEADER(1, 15, \"text\")\n")
    subprocess.run(
        [_tool(), "--output_dir", str(tmp_path), "--xml_dir", "", "--std", "c++14",
         str(header)], capture_output=True, timeout=60)
