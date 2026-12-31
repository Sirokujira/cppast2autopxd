"""Declarations that have to WORK, not only parse, on both backends.

cython accepting the pxd is not enough here: ``int pass_`` compiles under
cython and then names a member the C++ class does not have.  So every case
is built with a C++ compiler and called.
"""

import os
import shutil
import subprocess
import sys
import sysconfig

import pytest

from cppast2autopxd import generate_pxd
from cppast2autopxd.cppast_backend import find_cppast_tool, generate_pxd_cppast

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
FIXTURES = os.path.join(REPO, "cpp", "tests", "input")
IN_REPO_TOOL = os.path.join(REPO, "cpp", "cppast_autopxd")


def _tool():
    if os.path.isfile(IN_REPO_TOOL) and os.access(IN_REPO_TOOL, os.X_OK):
        return IN_REPO_TOOL
    return find_cppast_tool()


@pytest.fixture(params=["libclang", "cppast"])
def backend(request):
    if request.param == "cppast" and _tool() is None:
        pytest.skip("cppast_autopxd binary not built/installed")
    return request.param


def _generate(backend, name):
    header = os.path.join(FIXTURES, name + ".h")
    if backend == "cppast":
        return generate_pxd_cppast(header, tool=_tool()).text
    return generate_pxd(header).text


def _call(tmp_path, name, text, pyx):
    """Build *pyx* against the pxd and the header; return what f() returns."""
    (tmp_path / f"{name}.pxd").write_text(text, encoding="utf-8")
    (tmp_path / "use.pyx").write_text(pyx, encoding="utf-8")
    cython = subprocess.run(
        [sys.executable, "-m", "cython", "--cplus", "-3", "use.pyx"],
        cwd=tmp_path, capture_output=True, text=True,
    )
    assert cython.returncode == 0, text + cython.stderr
    compiler = shutil.which("g++") or shutil.which("clang++")
    if compiler is None or sys.platform == "win32":
        pytest.skip("no g++/clang++ to build the wrapper with")
    link = (["-undefined", "dynamic_lookup"] if sys.platform == "darwin" else [])
    build = subprocess.run(
        [compiler, "-std=c++17", "-shared", "-fPIC", *link, "-I", FIXTURES,
         "-I", sysconfig.get_paths()["include"], "use.cpp",
         "-o", "use" + sysconfig.get_config_var("EXT_SUFFIX")],
        cwd=tmp_path, capture_output=True, text=True,
    )
    assert build.returncode == 0, build.stderr
    run = subprocess.run(
        [sys.executable, "-c", "import use; print(use.f())"],
        cwd=tmp_path, capture_output=True, text=True,
    )
    assert run.returncode == 0, run.stderr
    return run.stdout.strip()


def test_reserved_names_reach_the_real_members(tmp_path, backend):
    text = _generate(backend, "reserved_names")
    assert 'pass_ "pass"' in text
    assert 'raise_ "demo::raise"' in text
    assert _call(tmp_path, "reserved_names", text, """\
from reserved_names cimport *

def f():
    cdef Pod pod
    cdef Reader reader
    cdef Holder holder
    cdef Pod.Inner inner
    reader.import_()
    reader.import_(2)
    return (pod.pass_, pod.in_[1], pod.async_ is NULL, reader.lambda_,
            Reader.global_(), reader.with_[int](12), <int> Reader.Kind.None_,
            raise_(1), yield_, <int> IF_, <int> pass_, <int> WORD,
            <int> Mode.On, holder.kept,
            inner.is_)
""") == "(3, 2.0, True, 10, 11, 12, 9, 2, 5, 4, 5, 6, 2, 6, 13)"


def test_what_cannot_be_renamed_is_skipped_aloud():
    result = generate_pxd(os.path.join(FIXTURES, "reserved_names.h"))
    warnings = "\n".join(result.warnings)
    assert "Mode.None" in warnings
    assert "type name 'is' is reserved" in warnings
    assert "Holder.held" in warnings


def test_inherited_members_are_usable(tmp_path, backend):
    text = _generate(backend, "base_classes")
    # Only what is a base is promoted; private bases are not declared.
    assert "cdef cppclass Point:" in text
    assert "cdef struct Alone:" in text
    assert "cdef cppclass Leaf(Named):" in text
    assert "cdef struct Three:" in text
    assert _call(tmp_path, "base_classes", text, """\
from base_classes cimport *

def f():
    cdef Leaf leaf
    cdef IntBox box
    cdef Pair[float] pair
    cdef Three three
    cdef Town town
    return (leaf.x, leaf.id, leaf.n, leaf.leaf(), box.value, box.extra,
            pair.value, pair.second, three.count, town.x, town.people)
""") == "(1.5, 2, 3, 4, 5, 6, 5.0, 8.0, 7, 1.5, 9)"


def test_anonymous_namespace_members_are_reachable(tmp_path, backend):
    text = _generate(backend, "anonymous_namespace")
    assert 'namespace "a::"' not in text
    assert 'namespace ""' not in text
    assert _call(tmp_path, "anonymous_namespace", text, """\
from anonymous_namespace cimport *

def f():
    cdef Inner inner
    return hidden(), shown(inner), top()
""") == "(2, 3, 4)"


def test_const_and_restrict_pointers_and_global_arrays(tmp_path):
    header = tmp_path / "cptr.h"
    header.write_text(
        "#pragma once\n"
        "extern const char* const TITLE;\n"
        "extern int table[2][4];\n"
        "extern int open_ended[];\n"
        "const int* const origin();\n"
        "int len(const char* __restrict a, int* const b);\n"
    )
    result = generate_pxd(str(header))
    assert result.warnings == []
    for line in ("const char* TITLE", "int table[2][4]", "int open_ended[]",
                 "const int* origin()", "int len(const char* a, int* b)"):
        assert line in result.text
    (tmp_path / "cptr.pxd").write_text(result.text)
    (tmp_path / "use.pyx").write_text("cimport cptr\n")
    proc = subprocess.run(
        [sys.executable, "-m", "cython", "--cplus", "-3", "use.pyx"],
        cwd=tmp_path, capture_output=True, text=True,
    )
    assert proc.returncode == 0, proc.stderr


def test_scaffold_wraps_a_reserved_method_name(tmp_path):
    header = tmp_path / "job.h"
    header.write_text(
        "#pragma once\n"
        "class Job { public: Job(int from = 1); int import(int lambda); };\n"
    )
    proc = subprocess.run(
        [sys.executable, "-m", "cppast2autopxd", str(header),
         "-o", str(tmp_path / "job.pxd"),
         "--pyx-scaffold", str(tmp_path / "wrap_job.pyx")],
        capture_output=True, text=True,
    )
    assert proc.returncode == 0, proc.stderr
    text = (tmp_path / "wrap_job.pyx").read_text()
    assert "def import_(self, int lambda_):" in text
    proc = subprocess.run(
        [sys.executable, "-m", "cython", "--cplus", "-3", "wrap_job.pyx"],
        cwd=tmp_path, capture_output=True, text=True,
    )
    assert proc.returncode == 0, text + proc.stderr


def test_forward_declared_types_keep_their_members(tmp_path, backend):
    text = _generate(backend, "forward_decls")
    # a forward declaration nothing needs is not repeated
    assert text.count("Unused") == 1
    assert _call(tmp_path, "forward_decls", text, """\
from forward_decls cimport *

def f():
    cdef Owner owner
    cdef Part part
    cdef Pod pod
    cdef Either either
    cdef Box[int] box
    cdef list_t item
    owner.part = &part
    owner.pod = &pod
    owner.either = &either
    owner.box = &box
    either.i = 5
    item.next = &item
    item.value = 6
    pod.grid[1][2] = 7
    return (owner.part.v, owner.pod.z, owner.either.i, owner.box.value,
            owner.part.owner is NULL, item.next.next.value, owner.pod.grid[1][2],
            <int> owner.mode == <int> Mode.Fast, first(&item))
""") == "(1, 2, 5, 4, True, 6, 7, True, 6)"


def test_modern_class_syntax(tmp_path, backend):
    text = _generate(backend, "modern_syntax")
    assert "ctypedef enum Level:" in text and text.count("cdef enum:") == 2
    for gone in ("hidden", "secret", "noexcept", "volatile", "mutable",
                 "final", "specialized"):
        assert not [line for line in text.splitlines()
                    if gone in line and "#" not in line], gone
    assert _call(tmp_path, "modern_syntax", text, """\
from modern_syntax cimport *
from libcpp.functional cimport function

def f():
    cdef Impl impl
    cdef Shape* shape = &impl
    cdef Record record
    cdef Defaulted[int] defaulted
    record.cached = 3
    defaulted.value = 9
    return (shape.run(1), impl.quiet(), impl.vol(), not impl, True if impl else False,
            record.cached, record.flag, defaulted.value,
            <int> LOW, <int> HIGH, padded(1), padded(1, 2),
            padded(1, 2, b"x"))
""") == "(2, 3, 4, True, False, 3, 1, 9, -1, 4, 105, 6, 5)"


def test_cppast_never_hides_what_it_leaves_out():
    if _tool() is None:
        pytest.skip("cppast_autopxd binary not built/installed")
    text = _generate("cppast", "modern_syntax")
    for name in ("member pos", "specialization of Defaulted", "variadic template count",
                 "alias template Boxed", "function callback", "conversion operator int",
                 "std::array"):
        assert [line for line in text.splitlines()
                if "# skipped:" in line and name in line], name


def test_template_that_cannot_move_up_is_reported(tmp_path, backend):
    """Box needs Late, declared after the first use of Box."""
    header = tmp_path / "stuck.h"
    header.write_text(
        "#pragma once\n"
        "template <class T> struct Box;\n"
        "struct User { Box<int>* box; int id; };\n"
        "struct Late { int v; };\n"
        "template <class T> struct Box { Late late; T value; };\n"
    )
    if backend == "cppast":
        result = generate_pxd_cppast(str(header), tool=_tool())
    else:
        result = generate_pxd(str(header))
    assert any("Box" in w for w in result.warnings), result.warnings
    (tmp_path / "stuck.pxd").write_text(result.text)
    (tmp_path / "use.pyx").write_text(
        "cimport stuck\n\ndef f():\n    cdef stuck.Box[int] b\n"
        "    b.late.v = 1\n    return b.late.v\n"
    )
    proc = subprocess.run(
        [sys.executable, "-m", "cython", "--cplus", "-3", "use.pyx"],
        cwd=tmp_path, capture_output=True, text=True,
    )
    assert proc.returncode == 0, result.text + proc.stderr
