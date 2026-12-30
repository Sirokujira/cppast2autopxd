"""Shapes that made cython reject the output for headers in /usr/include.

``cpp/tests/input/real_world.h`` carries them; both backends generate it,
a wrapper uses the result, and a C++ compiler checks that wrapper against
the header.
"""

import os
import shutil
import subprocess
import sys
import sysconfig

import pytest

from cppast2autopxd import generate_pxd
from cppast2autopxd.cppast_backend import find_cppast_tool, generate_pxd_cppast

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
INPUT = os.path.join(REPO, "cpp", "tests", "input")
IN_REPO_TOOL = os.path.join(REPO, "cpp", "cppast_autopxd")

WRAPPER = """\
# distutils: language = c++
from real_world cimport *

cdef void callback(int code, void *user) noexcept nogil:
    pass

def use():
    on_event(callback)
    cdef DefaultRepresentation[int] representation
    representation.makeShared()
    representation.base()
    cdef has_allocator[int] trait
    trait.value()
    cdef Value value
    cdef Value total = value + value
    cdef LinkedList[int] items
    cdef LinkedList[int].iterator it = items.begin()
    cdef LinkedList[int].const_iterator *other = (
        new LinkedList[int].const_iterator(it))
    print(it.value(), other.value(), it == other[0], total.size())
"""
if sys.platform != "win32":
    WRAPPER += "    return read_some(NULL, 0)\n"


def _tool():
    tool = IN_REPO_TOOL if os.access(IN_REPO_TOOL, os.X_OK) else find_cppast_tool()
    if tool is None:
        pytest.skip("cppast_autopxd binary not built/installed")
    return tool


def _generate(backend):
    header = os.path.join(INPUT, "real_world.h")
    if backend == "libclang":
        return generate_pxd(header)
    return generate_pxd_cppast(header, tool=_tool())


def _cythonize(tmp_path, pyx):
    return subprocess.run(
        [sys.executable, "-m", "cython", "-3", "--cplus", str(pyx)],
        capture_output=True, text=True, cwd=tmp_path,
    )


@pytest.mark.parametrize("backend", ["libclang", "cppast"])
def test_wrapper_compiles(tmp_path, backend):
    result = _generate(backend)
    (tmp_path / "real_world.pxd").write_text(result.text)
    pyx = tmp_path / "use_real_world.pyx"
    pyx.write_text(WRAPPER)
    proc = _cythonize(tmp_path, pyx)
    assert proc.returncode == 0, proc.stderr

    compiler = shutil.which("g++") or shutil.which("clang++")
    include = sysconfig.get_paths()["include"]
    if (sys.platform == "win32" or compiler is None
            or not os.path.isfile(os.path.join(include, "Python.h"))):
        return
    proc = subprocess.run(
        [compiler, "-std=c++14", "-fsyntax-only", "-I", INPUT, "-I", include,
         "use_real_world.cpp"],
        capture_output=True, text=True, cwd=tmp_path,
    )
    assert proc.returncode == 0, proc.stderr


@pytest.mark.parametrize("backend", ["libclang", "cppast"])
def test_what_is_left_out_is_reported(backend):
    result = _generate(backend)
    declared = "\n".join(
        line for line in result.text.splitlines()
        if not line.lstrip().startswith("#")
    )
    reported = result.text + "\n".join(result.warnings)
    for name in ("operator&&", "operator new", "KeyPtr", "std::exception",
                 "'object'" if backend == "libclang" else "cppclass object"):
        assert name in reported
        assert name not in declared
    assert "posix" not in declared
    assert "Key" not in declared


@pytest.mark.parametrize("backend", ["libclang", "cppast"])
def test_same_name_in_another_scope_is_another_type(backend):
    """`typename CloudT::Ptr` was declared as the class's own Ptr, and
    `std::exception` as the header's own: cython accepts both, and the
    C++ compiler rejects them, or worse."""
    declared = "\n".join(
        line for line in _generate(backend).text.splitlines()
        if not line.lstrip().startswith("#")
    )
    for name in ("CloudPtr", "setInput", "setSurface", "rethrow"):
        assert name not in declared
    assert "Ptr clone()" in declared
    assert "void report(const exception& error)" in declared


def test_c_function_without_a_prototype(tmp_path):
    """`void f();` in C has no parameter information (libde265/de265.h)."""
    header = tmp_path / "old_style.h"
    header.write_text("void f();\nint g(int a, ...);\n")
    text = generate_pxd(str(header), language="c").text
    assert "void f()" in text
    assert "int g(int a, ...)" in text


def test_method_named_like_its_return_type(tmp_path):
    """XnCppWrapper.h.  cython resolves the name to the method in every
    declaration after it, so such a method goes last."""
    header = tmp_path / "maps.h"
    header.write_text("""\
class DepthMap {
public:
    int width() const;
};
class Generator {
public:
    const DepthMap &DepthMap() const;
    int scale(const class DepthMap &map) const;
};
""")
    text = generate_pxd(str(header)).text
    assert text.index("int scale(") < text.index("DepthMap& DepthMap()")
    (tmp_path / "maps.pxd").write_text(text)
    pyx = tmp_path / "use_maps.pyx"
    pyx.write_text("from maps cimport Generator\n")
    proc = _cythonize(tmp_path, pyx)
    assert proc.returncode == 0, proc.stderr


def test_out_of_class_member_template_is_not_a_function():
    text = _generate("libclang").text
    assert text.count("convert[U]") == 1
