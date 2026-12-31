"""Typedefs of other headers are written out, not skipped, by both backends."""

import re

import pytest

from cppast2autopxd import generate_pxd
from cppast2autopxd.cppast_backend import generate_pxd_cppast
from test_real_world import INPUT, _cythonize, _tool
from test_undeclared_types import _declared

HEADER = INPUT + "/foreign_types.h"

WRAPPER = """\
# distutils: language = c++
from libcpp.vector cimport vector
from foreign_types cimport *

def use():
    cdef Stream stream
    cdef Own own
    cdef vector[int] ids
    cdef const unsigned char *data = NULL
    cdef Table table
    copy(NULL, NULL, NULL, NULL)
    stream.total = checksum(0, data, 0)
    return own_value(&own) + find(ids, 1).size() + is_open(3) + table.rows()
"""


@pytest.fixture(scope="module", params=["libclang", "cppast"])
def text(request):
    if request.param == "libclang":
        return generate_pxd(HEADER).text
    return generate_pxd_cppast(HEADER, tool=_tool()).text


def test_wrapper_cythonizes(tmp_path, text):
    (tmp_path / "foreign_types.pxd").write_text(text)
    pyx = tmp_path / "use_foreign.pyx"
    pyx.write_text(WRAPPER)
    proc = _cythonize(tmp_path, pyx)
    assert proc.returncode == 0, proc.stderr


@pytest.mark.parametrize("line", [
    r"unsigned long checksum\(unsigned long start, const unsigned char\* data, "
    r"unsigned long size\)",
    r"void copy\(void\* to, const char\* from_?.*, void\* third, void\*\* slots\)",
    r"bool is_open\((int64_t|long|long long) offset\)",
    r"vector\[int\] find\(const vector\[int\]& from_?.*, int first\)",
    r"int own_value\(Own\* own\)", r"int depth\(void\* where\)",
    r"unsigned char\* next", r"unsigned char window\[16\]", r"unsigned long total",
    r"ctypedef void ?\(\*progress_t\)\(void\*.*, unsigned long.*\)",
    r"int plain_value\(Plain\* plain\)", r"ctypedef short count_t",
    r"(short|count_t) count_rows\(\)", r"ctypedef int Index", r"int rows\(\)",
    r"ctypedef enum mode_type:\n +MODE_OFF", r"mode_type mode\(\)",
])
def test_written_out(text, line):
    assert re.search(line, _declared(text)), text


@pytest.mark.parametrize("name", ["open_handle", "handle_t", "restrict", "ulong_t"])
def test_not_declared(text, name):
    assert name not in _declared(text)


def test_one_name_two_types_is_not_guessed(text):
    """`size_type` is unsigned in one class, long in the other."""
    declared = _declared(text)
    assert not re.search(r"^ +(?!unsigned int )\S.* count\(", declared, re.M)
    assert not re.search(r"^ +(?!long )\S.* total\(\)", declared, re.M)
