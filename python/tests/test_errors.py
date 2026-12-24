"""Damaged files and content that cannot be stored."""

import datetime
import os
import random
import subprocess
import sys
import threading

import numpy as np
import pytest

import moxi
from helper import FIXED, full_dataset, lists, masked, plain

fails = lambda match: pytest.raises(moxi.MoxiError, match=match)  # noqa: E731


@pytest.fixture(scope="module")
def good(tmp_path_factory):
    path = tmp_path_factory.mktemp("good") / "good.moxi"
    moxi.write(full_dataset(), path, file_written=FIXED)
    return path


def small():
    ds = moxi.Dataset(samples=["a", "b"])
    ds.add_axis("asv", ["x", "y", "z"], fields={"Genus": lists("g", None, "h"), "score": [1.0, 2, 3]})
    ds.add_matrix("counts", np.array([[1, 0, 2], [0, 0, 3]]), "asv")
    return ds


def test_no_file(tmp_path):
    for f in (moxi.read, moxi.info, moxi.validate, moxi.read_matrix):
        with pytest.raises(FileNotFoundError):
            f(tmp_path / "none.moxi")
        with pytest.raises(OSError):
            f(tmp_path)
        with pytest.raises(TypeError):
            f(1)
    with pytest.raises(FileNotFoundError):
        moxi.write(small(), tmp_path / "no" / "x.moxi")


def test_not_moxi(tmp_path):
    path = tmp_path / "x.moxi"
    for content in (b"", b"moxi", b"This is not a moxi file, but some text that is long enough to be one." * 3):
        path.write_bytes(content)
        for f in (moxi.read, moxi.info, moxi.validate, moxi.read_matrix):
            with fails("x.moxi"):
                f(path)


def test_truncated(good, tmp_path):
    data = good.read_bytes()
    path = tmp_path / "x.moxi"
    for n in list(range(0, 200, 7)) + list(range(200, len(data), 997)) + [len(data) - 1]:
        path.write_bytes(data[:n])
        with fails("."):
            moxi.read(path, verify=False)
    path.write_bytes(data + b"\0" * 8)
    with fails("trail|size"):
        moxi.read(path)


@pytest.mark.parametrize("sparse", [False, True])
def test_damaged(good, tmp_path, sparse):
    """A changed byte is an error when the file is verified. Otherwise it is an
    error or goes unnoticed, but never a crash."""
    data = good.read_bytes()
    path = tmp_path / "x.moxi"
    rng = random.Random(1)
    for at in [9, 12, 17] + [len(data) - k for k in range(1, 100)] + [rng.randrange(len(data)) for _ in range(100)]:
        bad = bytearray(data)
        bad[at] ^= rng.randrange(1, 256)
        path.write_bytes(bad)
        with fails("."):
            moxi.read(path, sparse=sparse)
        for f in (lambda p: moxi.read(p, verify=False, sparse=sparse), moxi.info, moxi.read_matrix):
            try:
                f(path)
            except moxi.MoxiError:
                pass


def test_bad_arrays(tmp_path):
    """Files whose checksums are right but whose arrays break the rules, which
    only the writer behind the package can make."""
    from moxi import _core

    path = str(tmp_path / "x.moxi")
    N = 0xFFFFFFFF

    def make(offsets, columns, symmetric=False, parent=None, row_map=None):
        w = _core.open_writer(path, 9, False, False)
        n = len(offsets) - 1
        ids = w.add_strings([f"s{i}" for i in range(n)])
        w.add_axis("sample", 1, ids)
        w.add_axis("f", 2, w.add_strings(["a", "b", "c"]))
        m = N if row_map is None else w.add_array(8, 0, 0, N, 0, n, None, np.array(row_map, np.uint32), None)
        number = w.begin_matrix("m", 0, 0 if symmetric else 1, m, N, n, n if symmetric else 3, symmetric, 6, 2)
        v = w.add_array(6, 0, 0, N, 0, len(columns), None, np.ones(len(columns), np.uint8), None)
        i = w.add_array(8, 0, 0, N, 0, len(columns), None, np.array(columns, np.uint32), None)
        o = w.add_array(9, 0, 0, N, 0, len(offsets), None, np.array(offsets, np.uint64), None)
        w.add_chunk(number, n, v, i, o)
        if parent is not None:
            p = w.add_array(8, 0, 0, N, 0, len(parent), None, np.array(parent, np.uint32), None)
            w.add_tree("t", 1, True, len(parent), p, N, N, N)
        w.finish(0, "test")

    make([0, 1, 3], [2, 0, 1], parent=[3, 3, 3, N])
    assert moxi.read(path).matrix().values.tolist() == [[0, 0, 1], [1, 1, 0]]
    for offsets, columns in (([0, 1, 3], [3, 0, 1]), ([0, 1, 3], [2, 1, 0]), ([0, 1, 3], [2, 1, 1]), ([1, 1, 3], [2, 0, 1]),
                             ([0, 4, 3], [2, 0, 1]), ([0, 1, 2], [2, 0, 1]), ([0, 2 ** 64 - 1, 3], [2, 0, 1]),
                             ([0, 1, 3], [2 ** 32 - 1, 0, 1])):
        make(offsets, columns)
        for sparse in (False, True):
            with fails("offsets|column"):
                moxi.read(path, verify=False, sparse=sparse)
            with fails("offsets|column"):
                moxi.read(path, sparse=sparse)
    make([0, 1, 2], [1, 1], symmetric=True)
    with fails("column"):
        moxi.read(path, verify=False)
    make([0, 1, 3], [2, 0, 1], row_map=[0, 2])
    with fails("map"):
        moxi.read(path, verify=False)
    for parent in ([3, 3, 3, 3], [N, 3, 3, 9], [2, 3, 3, N], [4, 4, 4, 3, N], [4, 4, 4, N, N], [3, 3, 3, N, N], [3, 3, 3, 4]):
        make([0, 1, 3], [2, 0, 1], parent=parent)
        with fails("tree|parent|node"):
            moxi.read(path, verify=False)


def test_core_checks_buffers(tmp_path):
    """The extension module trusts no size that it is given."""
    from moxi import _core

    N = 0xFFFFFFFF
    w = _core.open_writer(str(tmp_path / "x.moxi"), 0, False, False)
    eight = np.arange(1, dtype=np.uint64)
    for args in [(4, 0, 0, N, 0, 3, None, np.zeros(2, np.int32), None), (4, 0, 0, N, 0, 1, None, np.zeros(2, np.int32), None),
                 (4, 0, 0, N, 0, 1, np.zeros(2, np.uint8), np.zeros(1, np.int32), None),
                 (12, 0, 0, N, 0, 1, None, eight, b""), (12, 0, 0, N, 0, 1, None, np.array([0, 5], np.uint64), b"abc"),
                 (13, 0, 0, 7, 0, 0, None, eight, None), (0, 0, 0, N, 0, 0, None, b"", None), (99, 0, 0, N, 0, 0, None, b"", None),
                 (4, 0, 0, N, 0, 2 ** 62, None, b"", None), (4, 0, 0, N, 0, 1, None, np.zeros(9, np.uint8)[1:5], None),
                 (6, 1, 0, 9, 0, 1, None, b"\0", None), (8, 4, 0, N, 5, 1, None, np.zeros(1, np.uint32), None)]:
        with fails("."):
            w.add_array(*args)
    with pytest.raises(TypeError):
        w.add_array(4, 0, 0, N, 0, 1, None, "text", None)
    with pytest.raises(BufferError if sys.version_info < (3, 0) else (BufferError, ValueError)):
        w.add_array(4, 0, 0, N, 0, 2, None, np.zeros(4, np.int32)[::2], None)
    with pytest.raises(TypeError):
        w.add_strings([1])
    with fails("array"):
        w.add_axis("a", 1, 5)
    w.add_tree("t", 9, True, 5, 9, 9, 9, 9)
    with fails("."):
        w.finish(0, "x")
    w.close()
    w.close()
    for f in (lambda: w.add_strings([]), lambda: w.finish(0, "x"), lambda: w.add_axis("a", 1, 0)):
        with fails("closed"):
            f()
    for cls in (type(w), _core.open_file.__self__.__class__):
        try:
            empty = cls()
        except TypeError:
            continue
        if cls is type(w):
            with fails("closed"):
                empty.add_strings([])


def test_failed_write(tmp_path):
    """Leaves nothing behind, and an existing file as it was."""
    path = tmp_path / "x.moxi"
    sha256 = moxi.write(small(), path)
    ds = small()
    ds.attributes["nonsense"] = "x"
    with fails("not registered"):
        moxi.write(ds, path)
    moxi.write(ds, tmp_path / "y.moxi", allow_unregistered=True)
    assert moxi.read(tmp_path / "y.moxi").attributes["nonsense"] == "x"
    ds = small()
    ds.trees.append(moxi.Tree(np.array([3, 3, 4, 4, -1]), "asv", length=[0.0] * 4 + [np.inf]))
    ds.trees[0].parent[0] = 0  # found by the validation only
    with fails("does not make a valid moxi file"):
        moxi.write(ds, path)
    assert sorted(os.listdir(tmp_path)) == ["x.moxi", "y.moxi"]
    assert moxi.read(path).sha256 == sha256
    with pytest.raises(OSError):
        moxi.write(small(), tmp_path)
    for f in (moxi.read, lambda name: moxi.write(small(), name)):
        with pytest.raises(ValueError):
            f(str(tmp_path / "zero\0byte.moxi"))


def test_file_names(tmp_path):
    for name in ("d\u00e9j\u00e0.moxi", "\u65e5\u672c \u0436.moxi", "\U0001f9ec.moxi"):
        for _ in range(2):  # the second time over the first file
            sha256 = moxi.write(small(), tmp_path / name)
        assert moxi.read(tmp_path / name).sha256 == sha256
        assert os.listdir(tmp_path) == [name]
        os.remove(tmp_path / name)


def test_arguments(tmp_path):
    path = tmp_path / "x.moxi"
    for options in ({"level": 0}, {"level": 23}, {"level": 1.5}, {"chunk_entries": 0}, {"file_written": "today"},
                    {"file_written": np.datetime64("NaT", "us")}, {"file_writer": ""}, {"file_writer": 1}, {"file_writer": "a\0b"},
                    {"file_writer": "\ud800"}):
        with fails(next(iter(options))):
            moxi.write(small(), path, **options)
    with fails("Dataset"):
        moxi.write({}, path)


@pytest.mark.parametrize("values, match", [
    ([1j, 2j], "complex"), (np.array([1j, 2]), "complex128"), ([b"x", b"y"], "bytes"), (np.array([b"x", b"y"]), "S1"),
    ([1, "a"], "same type"), ([True, 1], "same type"), ([1], "1 elements, not 2"), (5, "vector"), ("ab", "vector"),
    (np.zeros((2, 2)), "2 dimensions"), (np.array([1, 2], "m8[s]"), "timedelta"), (np.array(["2020", "2021"], "M8[Y]"), "string"),
    (np.array([2 ** 50, 0], "M8[s]"), "range"), ([2 ** 64, 1], "64 bits"), ([-1, 2 ** 63], "64 bits"),
    ([datetime.date(2020, 1, 1), datetime.datetime(2020, 1, 1)], "mixed"), ([[1], ["a"]], "same type"),
    ([[[1], [2]], []], "no lists of lists"),
    (np.array([2 ** 40, 0], "M8[D]"), "out of range"), ([np.zeros((1, 1)), None], "vector"),
    ([moxi.Enum([0], ["a"]), moxi.Enum([0], ["b"])], "same levels"), ([moxi.Ref([0], "a"), moxi.Ref([0], "b")], "same axis"),
    (moxi.Ref([0, 2], "sample"), "out of range"), (moxi.Ref([0, 1], "nothing"), "does not exist"), (["a\0", "b"], "UTF-8|zero"),
    (["\ud800", "b"], "surrogate"), ({1, 2}, "vector|element"), ([{1: 2}, {}], "dict")], ids=repr)
def test_fields(tmp_path, values, match):
    ds = small()
    ds.samples.fields["bad"] = values
    with fails(match) as e:
        moxi.write(ds, tmp_path / "x.moxi")
    assert "bad" in str(e.value)


def test_field_info(tmp_path):
    def bad(match, value=(1, None), **info):
        ds = small()
        ds.samples.fields["f"] = list(value)
        ds.samples.field_info["f"] = moxi.FieldInfo(**info)
        with fails(match):
            moxi.write(ds, tmp_path / "x.moxi")

    for type in ("int128", "uint8", ("list",), ("list", "list"), ("integer", "integer")):
        bad("unknown type", type=type)
    bad("Enum", reason=["x", None])
    bad("Enum", reason=moxi.Enum([0], ["x"]))
    bad("not missing", reason=moxi.Enum([0, 0], ["x"]))
    bad("one string", attributes={"unit": 5})
    bad("does not exist", ref="nothing")
    # a type that does not fit is ignored
    ds = small()
    ds.samples.fields.update(f=np.array([1, 300.5]), g=np.array([1, 300.0]), h=[1, 2], i=[1, 2 ** 60 + 1])
    ds.samples.field_info.update(f=moxi.FieldInfo(type="integer"), g=moxi.FieldInfo(type="integer"),
                                 h=moxi.FieldInfo(type="float64"), i=moxi.FieldInfo(type="float64"))
    moxi.write(ds, tmp_path / "x.moxi")
    f = moxi.read(tmp_path / "x.moxi", pandas=False).samples.fields
    assert [f[k].dtype.name for k in "fghi"] == ["float64", "int64", "float64", "int64"]


@pytest.mark.parametrize("key, value, match", [
    ("title", 5, "one string"), ("title", ["a"], "one string"), ("data_owner", 5, "sequence of strings"),
    ("identifier", "", "empty"), ("derived_from", ["abc"], "sha256"), ("default", "nothing", "name of a matrix"),
    ("default", None, "name of a matrix"), ("Title", "x", "form|key"), ("test:x", {"a": 1}, "dict"), ("test:x", b"a", "bytes"),
    ("test:x", object(), "object"), ("", "x", "name"), (5, "x", "name"), ("sha256", "x", "not an attribute")])
def test_attributes(tmp_path, key, value, match):
    ds = small()
    ds.attributes[key] = value
    with fails(match):
        moxi.write(ds, tmp_path / "x.moxi")


def test_building():
    ds = small()
    a = np.zeros((2, 3))
    for match, call in {
        "already is an axis": lambda: ds.add_axis("asv", ["a"]),
        "only the first": lambda: ds.add_axis("t", ["a"], role="sample"),
        "role must be": lambda: ds.add_axis("t", ["a"], role="thing"),
        "unique": lambda: ds.add_axis("t", ["a", "a"]),
        "not empty": lambda: ds.add_axis("t", ["a", ""]),
        "must be strings": lambda: ds.add_axis("t", [1, 2]),
        "sequence of strings": lambda: ds.add_axis("t", "abc"),
        "2 elements, not 1": lambda: ds.add_axis("t", ["a"], fields={"x": [1, 2]}),
        "already is a matrix": lambda: ds.add_matrix("counts", a, "asv"),
        "no axis 'new'": lambda: ds.add_matrix("new", a),
        "no axis 'other'": lambda: ds.add_matrix("new", a, "asv", row_axis="other"),
        "two dimensions": lambda: ds.add_matrix("new", a[0], "asv"),
        "numbers or booleans": lambda: ds.add_matrix("new", a.astype(str), "asv"),
        "not a matrix|two dim": lambda: ds.add_matrix("new", [[1, 2], [3]], "asv"),
        "there are 2, but 3 entries": lambda: ds.add_matrix("new", a[:, :2], "asv"),
        "is not on the axis": lambda: ds.add_matrix("new", a, "asv", row_ids=["a", "q"]),
        "2 identifiers|2, but 1": lambda: ds.add_matrix("new", a, "asv", row_ids=["a"]),
        "unique|twice": lambda: ds.add_matrix("new", a, "asv", row_ids=["a", "a"]),
        "cannot hold": lambda: ds.add_matrix("new", a + 0.5, "asv", type="integer"),
        "unknown type": lambda: ds.add_matrix("new", a, "asv", type="string"),
        "too large": lambda: ds.add_matrix("new", a + 1e300, "asv", type="float32"),
        "not symmetric": lambda: ds.add_matrix("new", a, "asv", symmetric=True),
        "1 elements, not 2": lambda: ds.add_matrix("new", a, "asv", row_fields={"x": [1]}),
        "no field 'Species'": lambda: ds.add_hierarchy(["Genus", "Species"]),
        "at least one": lambda: ds.add_hierarchy("Genus"),
        "one element per level": lambda: ds.add_hierarchy(["Genus"], confidence=[]),
        "vector of integers": lambda: ds.add_tree([0.5, 1]),
        "at least one node": lambda: ds.add_tree([2, 2]),
        "no children": lambda: ds.add_tree([4, 4, 4, 4, -1]),
        "after its child": lambda: ds.add_tree([3, 3, 3, 0]),
        "out of range": lambda: ds.add_tree([3, 3, 9, -1]),
        "has no parent": lambda: ds.add_tree([3, 3, 4, -1, -1]),
        "no hash": ds.derive,
        "there is no tree": ds.tree,
        "no hierarchy": ds.hierarchy,
        "no matrix 'x'": lambda: ds.matrix("x"),
    }.items():
        before = plain(ds)
        with fails(match):
            call()
        assert plain(ds) == before
    with fails("samples"):
        moxi.Dataset(a, features=["x", "y", "z"])
    with fails("features"):
        moxi.Dataset(a, samples=["a", "b"])
    with fails("must be a dict"):
        moxi.Dataset({"m": a, "n": a}, samples=["a", "b"], features=["x", "y", "z"])
    with fails("no matrix 'q'"):
        moxi.Dataset({"m": a}, samples=["a", "b"], features={"q": ["x", "y", "z"]})
    with fails("levels"):
        moxi.Enum([0, 2], ["a", "b"])
    with fails("unique"):
        moxi.Enum([0], ["a", "a"])
    with fails("not a level"):
        moxi.Enum.from_strings(["a", "z"], ["a"])


def test_changed_parts(tmp_path):
    """What is changed directly is checked when the dataset is written."""
    def bad(match, change):
        ds = small()
        change(ds)
        with fails(match):
            moxi.write(ds, tmp_path / "x.moxi")
        assert not (tmp_path / "x.moxi").exists()

    m = lambda ds: ds.matrices["counts"]  # noqa: E731
    bad("not on the axis", lambda ds: ds.axes.update(asv=moxi.Axis(["x", "y"])))
    bad("2, but 3 identifiers", lambda ds: setattr(m(ds), "values", np.zeros((2, 2))))
    bad("no axis 'q'", lambda ds: setattr(m(ds), "col_axis", "q"))
    bad("marked as symmetric", lambda ds: setattr(m(ds), "symmetric", True))
    bad("first axis", lambda ds: setattr(ds.samples, "role", "other"))
    bad("no sample axis", lambda ds: ds.axes.clear())
    bad("unique", lambda ds: setattr(ds.samples, "ids", ["a", "a"]))
    bad("must be an Axis", lambda ds: ds.axes.update(q={}))
    bad("must be a Matrix", lambda ds: ds.matrices.update(q=np.zeros((2, 3))))
    bad("no name", lambda ds: ds.matrices.update({"": m(ds)}))
    bad("DataFrame or a dict", lambda ds: setattr(ds.samples, "fields", [1, 2]))
    bad("strings", lambda ds: ds.samples.fields.update({5: [1, 2]}))
    bad("no field 'q'", lambda ds: ds.hierarchies.append(moxi.Hierarchy(["q"], "asv")))
    bad("no levels", lambda ds: ds.hierarchies.append(moxi.Hierarchy([], "asv")))
    bad("string|enum", lambda ds: ds.hierarchies.append(moxi.Hierarchy(["score"], "asv")))
    bad("5 numbers", lambda ds: ds.trees.append(moxi.Tree(np.array([3, 3, 4, 4, 5]), "asv", length=[1.0])))
    bad("2 strings", lambda ds: ds.trees.append(moxi.Tree(np.array([3, 3, 4, 4, 5]), "asv", label=[1, 2])))
    bad("same name", lambda ds: ds.trees.extend([moxi.Tree(np.array([3, 3, 3, 4]), "asv")] * 2))
    bad("elements, not", lambda ds: setattr(ds, "history", {"a": [1, 2], "b": [1]}))


def test_missing_under_the_mask(tmp_path):
    """What is under a mask does not get into the file."""
    a = masked([300, 5], np.int64, 0)
    ds = moxi.Dataset(samples=moxi.Axis(["a", "b"], {"x": a}))
    ds.add_matrix("m", np.ma.masked_array([[1e300, 1], [2, 3]], mask=[[1, 0], [0, 0]]), col_ids=["x", "y"])
    moxi.write(ds, tmp_path / "x.moxi")
    back = moxi.read(tmp_path / "x.moxi", pandas=False)
    assert back.samples.fields["x"].data[0] == 0
    assert back.matrix().values.dtype == np.float64 and back.matrix().values.data[0, 0] == 0


def test_threads(good):
    """Reading in several threads at once, and one file object in many."""
    from moxi import _core

    want = plain(moxi.read(good, pandas=False))
    out, errors = [], []

    def work():
        out.append(plain(moxi.read(good, pandas=False)) == want)

    file = _core.open_file(str(good))

    def share():
        for _ in range(30):
            try:
                file.validate()
            except moxi.MoxiError as e:
                errors.append(str(e))

    threads = [threading.Thread(target=f) for f in [work] * 6 + [share] * 4]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert out == [True] * 6
    assert set(errors) <= {"the file is in use by another thread"}
    file.close()


def test_no_leaks(good, tmp_path):
    """Reading and failing over and over does not make the process grow."""
    if not sys.platform.startswith("linux"):
        pytest.skip("reads /proc")
    code = f"""
import resource, moxi, numpy as np
def rss():
    return int(open('/proc/self/statm').read().split()[1]) * resource.getpagesize()
bad = open({str(good)!r}, 'rb').read()
open({str(tmp_path / 'bad.moxi')!r}, 'wb').write(bad[:3000] + bytes([bad[3000] ^ 1]) + bad[3001:])
def once():
    ds = moxi.read({str(good)!r}, pandas=False)
    moxi.write(ds, {str(tmp_path / 'out.moxi')!r})
    moxi.info({str(good)!r})
    for f in (moxi.read, moxi.validate):
        try: f({str(tmp_path / 'bad.moxi')!r})
        except moxi.MoxiError: pass
    ds.attributes['bad'] = 'x'
    try: moxi.write(ds, {str(tmp_path / 'out.moxi')!r})
    except moxi.MoxiError: pass
for _ in range(40): once()
a = rss()
for _ in range(160): once()
print(rss() - a)
"""
    grown = int(subprocess.run([sys.executable, "-c", code], stdout=subprocess.PIPE, check=True).stdout)
    assert grown < 3_000_000
