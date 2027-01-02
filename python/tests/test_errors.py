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
    ds.add_axis("asv", ["x", "y", "z"], feature=True, fields={"Genus": lists("g", None, "h"), "score": [1.0, 2, 3]})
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


def test_core_checks_buffers(tmp_path):
    """The extension module trusts no size that it is given."""
    from moxi import _core

    N = 0xFFFFFFFF
    w = _core.open_writer(str(tmp_path / "x.moxi"), 0, False, 0, False)
    i32, u64, bits = np.zeros(2, np.int32), np.array([0, 2, 1], np.uint64), np.zeros(2, np.uint8)
    for args in [(i32, 4, 0, 3, None, 0, 0), (i32, 4, 0, 1, None, 0, 0), (i32[:1], 4, 0, 1, bits, 0, 0), (b"", 0, 0, 0, None, 0, 0),
                 (b"", 1, 0, 0, None, 0, 0), (b"", 12, 0, 0, None, 0, 0), (b"", 99, 0, 0, None, 0, 0), (b"", 4, 0, 2 ** 62, None, 0, 0),
                 (np.zeros(9, np.uint8)[1:5], 4, 0, 1, None, 0, 0), (i32, 4, 13, 2, None, 0, 0), (i32, 4, 300, 2, None, 0, 0),
                 (i32, 4, 0, 2, None, 1, 0), (i32, 4, 0, 2, None, 9, 0), (i32, 4, 0, 2, None, 4, 5)]:
        with fails("."):
            w.add_values(*args)
    for args in [(i32, 4, 0, 2, None, 9, False), (i32, 4, 0, 3, None, 0, False)]:
        with fails("."):
            w.add_enum(*args)
    for args in [(u64[:2], 1, None, 7), (u64, 1, None, 0), (u64, 2, None, 0), (u64[:2], 1, bits, 0)]:
        with fails("."):
            w.add_list(*args)
    cells = (np.zeros(6, np.float64), 11, 0, 6, None, False)
    ptr, idx = np.array([0, 1, 2], np.int32), np.array([0, 1], np.int32)
    two = (np.ones(2, np.uint8), 6, 0, 2, None, False)
    for shape, rest in [((2, 2), (*cells, None, None, 0)), ((3, 3), (*cells, None, None, 0)), ((0, 0), (*cells, None, None, 0)),
                        ((2 ** 63, 2), (*cells, None, None, 0)), ((3, 2), (*two, ptr, idx, 4)), ((2, 2), (*two, ptr, idx[:1], 4)),
                        ((2, 2), (*two, ptr, idx, 5)), ((2, 2), (*two, ptr, idx, 0)), ((2, 1), (*two, ptr, idx, 4)),
                        ((2, 2), (*two, ptr[::-1].copy(), idx, 4)), ((2, 2), (*two, ptr, -idx, 4)), ((2 ** 62, 2), (*two, ptr, idx, 4)),
                        ((2, 2), (*two, ptr + 1, idx, 4)), ((2, 2), (np.array([1, 2], np.uint8), 6, 1, 2, None, False, ptr, idx, 4))]:
        with pytest.raises(moxi.UsageError):
            w.add_matrix("m", 0, 0, N, N, *shape, False, False, *rest)
    with pytest.raises(TypeError):
        w.add_values("text", 4, 0, 1, None, 0, 0)
    with pytest.raises((BufferError, ValueError)):
        w.add_values(np.zeros(4, np.int32)[::2], 4, 0, 2, None, 0, 0)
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


def test_core_reads_only_what_is_there(good):
    from moxi import _core

    file = _core.open_file(str(good))
    n = file.directory()["matrices"][0][5]
    for read in (file.dense, file.sparse):
        for args in [(99, 0, n, 0), (0, 0, n + 1, 0), (0, n + 1, 0, 0), (0, 1, 2 ** 64 - 2, 0), (0, 0, n, 1), (0, 0, n, 12), (0, 0, n, -1)]:
            with fails("."):
                read(*args)
        assert read(0, n, 0, 0)[0] > 0
    for parent, n_tips in (([1], 5), ([0, 0], 1)):
        with pytest.raises(moxi.InvalidError):
            _core.check_tree(np.array(parent, np.uint32), n_tips)
    file.close()


def test_kinds(good, tmp_path):
    """Every kind of error has a class of its own."""
    assert all(issubclass(c, moxi.MoxiError) for c in (moxi.InvalidError, moxi.UnsupportedError, moxi.LimitError, moxi.UsageError, moxi.FileError))
    assert issubclass(moxi.MoxiError, ValueError) and issubclass(moxi.FileError, OSError)
    data = bytearray(good.read_bytes())
    path = tmp_path / "x.moxi"
    data[12] ^= 1
    path.write_bytes(data)
    for f in (moxi.read, moxi.validate):
        with pytest.raises(moxi.InvalidError, match="x.moxi"):
            f(path)
    data[10] = 77
    path.write_bytes(data)
    for f in (moxi.read, moxi.validate, moxi.info, moxi.read_matrix):
        with pytest.raises(moxi.UnsupportedError, match="x.moxi"):
            f(path)
    with pytest.raises(moxi.UsageError):
        moxi.read_matrix(good, "nothing")
    ds = small()
    ds.attributes[""] = "x"
    with pytest.raises(moxi.UsageError):
        moxi.write(ds, path)
    with pytest.raises(moxi.UsageError):
        small().add_axis("asv", ["x"])


def test_failed_write(tmp_path):
    """Leaves nothing behind, and an existing file as it was."""
    path = tmp_path / "x.moxi"
    sha256 = moxi.write(small(), path)
    ds = small()
    ds.attributes["a\tb"] = "x"
    with fails("control character"):
        moxi.write(ds, path)
    del ds.attributes["a\tb"]
    ds.attributes["Any key (1)"] = "x"
    moxi.write(ds, tmp_path / "y.moxi")
    assert moxi.read(tmp_path / "y.moxi").attributes["Any key (1)"] == "x"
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
    (moxi.Ref([0, 2], "samples"), "out of range"), (moxi.Ref([0, 1], "nothing"), "does not exist"), (["a\0", "b"], "UTF-8|zero"),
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
    ("default", None, "name of a matrix"), ("Ti\ntle", "x", "control character"), ("test:x", {"a": 1}, "dict"), ("test:x", b"a", "bytes"),
    ("test:x", object(), "object"), ("", "x", "name"), (5, "x", "name"), ("sha256", "x", "not an attribute")])
def test_attributes(tmp_path, key, value, match):
    ds = small()
    ds.attributes[key] = value
    with fails(match):
        moxi.write(ds, tmp_path / "x.moxi")


@pytest.mark.parametrize("name, value, match", [
    ("tool", [1, 2], "wants strings"), ("version", [1.2, None], "wants strings"),
    ("action", moxi.Enum([0, 0], ["a"]), "wants strings"), ("time", ["2025-01-01", None], "wants datetimes"),
    ("time", np.array(["2025-01-01", "NaT"], "datetime64[D]"), "wants datetimes"),
    ("citations", ["10.1/a", None], "wants lists of strings"), ("citations", [[1], None], "wants lists of strings"),
    ("environment", [["a"], None], "wants strings"), ("duration", ["1 s", None], "wants numbers"),
    ("duration", [True, False], "wants numbers"), ("inputs", [["x.moxi"], None], "sha256"), ("inputs", [[None], None], "sha256")])
def test_history(tmp_path, name, value, match):
    ds = small()
    ds.history = {name: value}
    with fails(f"history, field '{name}': .*{match}"):
        moxi.write(ds, tmp_path / "x.moxi")


def test_building():
    ds = small()
    a = np.zeros((2, 3))
    for match, call in {
        "already is an axis": lambda: ds.add_axis("asv", ["a"]),
        "must be True or False": lambda: ds.add_axis("t", ["a"], feature="yes"),
        "unique": lambda: ds.add_axis("t", ["a", "a"]),
        "not empty": lambda: ds.add_axis("t", ["a", ""]),
        "must be strings": lambda: ds.add_axis("t", [1, 2]),
        "sequence of strings": lambda: ds.add_axis("t", "abc"),
        "2 elements, not 1": lambda: ds.add_axis("t", ["a"], fields={"x": [1, 2]}),
        "already is a matrix": lambda: ds.add_matrix("counts", a, "asv"),
        "no axis 'new_cols'": lambda: ds.add_matrix("new", a),
        "no axis 'other'": lambda: ds.add_matrix("new", a, "asv", row_axis="other"),
        "two dimensions": lambda: ds.add_matrix("new", a[0], "asv"),
        "numbers or booleans": lambda: ds.add_matrix("new", a.astype(str), "asv"),
        "not a matrix|two dim": lambda: ds.add_matrix("new", [[1, 2], [3]], "asv"),
        "there are 2, but 3 entries": lambda: ds.add_matrix("new", a[:, :2], "asv"),
        "is not on the axis": lambda: ds.add_matrix("new", a, "asv", row_ids=["a", "q"]),
        "2 identifiers|2, but 1": lambda: ds.add_matrix("new", a, "asv", row_ids=["a"]),
        "unique|twice": lambda: ds.add_matrix("new", a, "asv", row_ids=["a", "a"]),
        "cannot hold": lambda: ds.add_matrix("new", a + 0.5, "asv", type="integer"),
        "'float64' cannot hold": lambda: ds.add_matrix("new", a.astype(np.int64) + 2 ** 53 + 1, "asv", type="float64"),
        "unknown type": lambda: ds.add_matrix("new", a, "asv", type="string"),
        "too large": lambda: ds.add_matrix("new", a + 1e300, "asv", type="float32"),
        "not symmetric": lambda: ds.add_matrix("new", a, "asv", symmetric=True),
        "1 elements, not 2": lambda: ds.add_matrix("new", a, "asv", row_fields={"x": [1]}),
        "no field 'Species'": lambda: ds.add_hierarchy(["Genus", "Species"]),
        "at least one": lambda: ds.add_hierarchy("Genus"),
        "one element per level": lambda: ds.add_hierarchy(["Genus"], confidence=[]),
        "vector of integers": lambda: ds.add_tree([0.5, 1]),
        "fewer nodes": lambda: ds.add_tree([2, 2]),
        "no children": lambda: ds.add_tree([4, 4, 4, 4, -1]),
        "comes after it": lambda: ds.add_tree([3, 3, 3, 0]),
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
    bad("first axis holds the samples", lambda ds: setattr(ds.samples, "feature", True))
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
