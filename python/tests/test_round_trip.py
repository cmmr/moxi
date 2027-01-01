"""Everything that is written comes back as it was."""

import datetime
import os

import numpy as np
import pytest

import moxi
from moxi._cells import expand
from helper import (
    CLEF, FIXED, HAS_PANDAS, HAS_SCIPY, HMP50, SAMPLES, STUDIES, TESTDATA, as_read, full_dataset, lists, masked, plain,
    round_trip, sample_fields)

files = pytest.mark.parametrize("path", STUDIES, ids=lambda p: p.stem)


def test_every_type(tmp_path):
    ds = full_dataset()
    back = round_trip(ds, tmp_path)
    fields, was = back.samples.fields, sample_fields()
    assert list(fields) == list(was)
    # Without a single element, only FieldInfo.type says what a list is of.
    assert back.samples.field_info["empty"].type == ("list", "integer")
    assert was.pop("empty")[2].dtype == object and fields["empty"][2].dtype == np.int64 and fields["empty"][1] is None
    for name, v in was.items():
        assert plain(fields[name]) == plain(as_read(v)), name
    assert np.signbit(fields["float64"][5]) and np.signbit(fields["float32"][5])
    # float32 stays float32 for a caller that asks for it, and other types as they are
    fields = round_trip(ds, tmp_path, float32=True).samples.fields
    for name, v in was.items():
        assert plain(fields[name]) == plain(v if name in ("float32", "singles") else as_read(v)), name


KINDS = {
    "small": ([1, 2, 3], "uint8", "int64"), "above_16_bit": ([1, 70000, 3], "uint32", "int64"),
    "above_31_bit": ([1, 2 ** 31, 3], "uint32", "int64"), "above_32_bit": ([1, 2 ** 40, 3], "uint64", "int64"),
    "negative": ([-1, 2 ** 31, 3], "int64", "int64"), "above_63_bit": (np.array([1, 2 ** 63, 3], np.uint64), "uint64", "uint64"),
    "whole": ([1.0, 2.0, 3.0], "float64", "float64"), "whole_large": ([1.0, 2.0 ** 31, 2.0 ** 40], "float64", "float64"),
    "fractions": ([0.5, 1, 2], "float64", "float64"), "nan": ([1, np.nan, 2], "float64", "float64")}


@pytest.mark.parametrize("pandas", [False, pytest.param(True, marks=pytest.mark.skipif(not HAS_PANDAS, reason="no pandas"))])
def test_the_kind_of_numbers(tmp_path, pandas):
    """Integers stay integers and floats stay floats, whatever the values are."""
    ids = ["a", "b", "c"]
    ds = moxi.Dataset(samples=moxi.Axis(ids, {k: np.array(v) for k, (v, _, _) in KINDS.items()}))
    for dtype in ("int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "uint64", "float32", "float64"):
        ds.samples.fields[f"from {dtype}"] = np.array([1, 2, 3], dtype)
        ds.samples.fields[f"missing {dtype}"] = masked([1, 2, 3], dtype)
        ds.attributes[f"test:{dtype}"] = np.array([1, 2, 3], dtype)
        ds.attributes[f"test:one_{dtype}"] = np.dtype(dtype).type(3)
    for k, (v, _, _) in KINDS.items():
        ds.add_matrix(k, np.array([v, v, v]), col_ids=["x", "y", "z"])
        ds.add_matrix(f"sparse {k}", np.diag(v), col_ids=["x", "y", "z"])
    path = tmp_path / "kinds.moxi"
    moxi.write(ds, path)
    stored = {m.name: m.type for m in moxi.info(path).matrices}
    x = round_trip(moxi.read(path, pandas=pandas), tmp_path)    # there and back twice
    for k, (v, stored_as, dtype) in KINDS.items():
        assert stored[k] == stored[f"sparse {k}"] == stored_as, k
        for got in (x.samples.fields[k], x.matrices[k].values[0], np.diag(x.matrices[f"sparse {k}"].values)):
            assert got.dtype == dtype, k
        np.testing.assert_array_equal(x.matrices[k].values[0], v)
        if k != "nan" or not pandas:
            np.testing.assert_array_equal(x.samples.fields[k], v)
    for name, v in ds.samples.fields.items():
        if name[:4] in ("from", "miss"):
            assert x.samples.fields[name].dtype == ("float64" if v.dtype.kind == "f" else "int64"), name
            assert x.samples.fields[name].tolist() == v.tolist(), name
    for name, v in ds.attributes.items():
        got = x.attributes[name]
        if "one_" in name:
            assert type(got) is int if v.dtype.kind in "iu" else isinstance(got, float), name
        else:
            assert got.dtype == ("float64" if v.dtype.kind == "f" else "int64"), name


@pytest.mark.parametrize("pandas", [False, pytest.param(True, marks=pytest.mark.skipif(not HAS_PANDAS, reason="no pandas"))])
@pytest.mark.parametrize("sparse", [False, True])
@pytest.mark.parametrize("options", [{}, {"level": None}, {"level": 1, "chunk_entries": 1}, {"chunk_entries": 7}], ids=str)
def test_whole_dataset(tmp_path, pandas, sparse, options):
    first = round_trip(full_dataset(), tmp_path)
    again = round_trip(round_trip(first, tmp_path, pandas, sparse, **options), tmp_path)
    assert plain(again) == plain(first)
    if not options:   # the same bytes, if float32 is not widened on the way
        first = round_trip(full_dataset(), tmp_path, float32=True)
        assert round_trip(round_trip(first, tmp_path, pandas, sparse, float32=True), tmp_path).sha256 == first.sha256


def test_parts(tmp_path):
    back = round_trip(full_dataset(), tmp_path)
    a = back.attributes
    assert a["test:int"] == 5 and type(a["test:int"]) is int
    assert a["test:true"] is True
    assert a["test:small"] == -5 and type(a["test:small"]) is int
    assert a["test:big"] == 2 ** 64 - 1
    assert a["comment"] is None
    assert a["test:flag"].ndim == 0 and np.ma.is_masked(a["test:flag"])
    assert a["data_owner"].tolist() == ["One Lab"]
    assert a["test:one"].shape == (1,)
    assert a["test:day"] == np.datetime64("2026-01-01", "D")
    assert a["test:level"].to_numpy()[()] == "b"
    assert a["test:ref"].index[()] == 2
    assert a["test:list"][()].tolist() == ["x", "y"]
    assert a["file_written"] == FIXED
    assert a["file_writer"] == "tests 1.0"

    m = back.matrices
    assert m["counts"].values.dtype == np.int64
    assert m["counts"].row_ids.tolist() == [SAMPLES[i] for i in (5, 0, 2, 3)]
    assert m["counts"].values[1, 0] == 70000 and m["counts"].values[1, 2] is np.ma.masked
    assert m["counts"].values.sum() == 70010
    v = m["intensity"].values
    assert v[1, 0] is np.ma.masked and np.isnan(v[2, 0]) and v[2, 0] is not np.ma.masked and np.signbit(v[3, 0])
    assert m["float32"].values.dtype == np.float64
    assert moxi.read_matrix(tmp_path / "round_trip.moxi", "float32", float32=True).values.dtype == np.float32
    assert m["coordinates"].values.dtype == np.float64
    assert m["member"].values.dtype == bool and m["member"].values.sum() == 3
    assert m["distance"].symmetric and m["symmetric_part"].symmetric
    assert np.array_equal(m["distance"].values, m["distance"].values.T)
    assert m["symmetric_part"].values[2, 2] is np.ma.masked
    assert m["big"].values[2, 3] == 2 ** 64 - 1
    assert back.matrix() is m["counts"]

    t = back.tree(axis="asv")
    assert t.parent.dtype == np.int64 and t.parent.tolist() == [5, 5, 6, 6, -1, 7, 7, -1]
    assert back.newick(axis="asv") == "((a:0.1,b:0.25)x:0.5,(c:0,d:2))root:0.75;"
    assert back.newick("clusters") == "[&U] ((s2,s\u00e93))0.75;"
    assert back.tree("clusters").rooted is False
    h = back.hierarchies[0]
    assert (h.levels, h.confidence) == (["Kingdom", "Phylum"], ["Kingdom confidence", None])
    assert list(back.hierarchy()) == ["Kingdom", "Phylum"]


@files
def test_studies(path, tmp_path):
    x = moxi.read(path, pandas=False)
    y = round_trip(x, tmp_path)
    assert plain(x) == plain(y)
    if HAS_PANDAS:
        z = round_trip(moxi.read(path, pandas=True, sparse=True), tmp_path)
        assert plain(x) == plain(z)
        assert z.sha256 == y.sha256


@pytest.mark.parametrize("shape", [(0, 0), (0, 3), (3, 0), (1, 1)])
@pytest.mark.parametrize("dtype", ["bool", "int64", "float64"])
@pytest.mark.parametrize("sparse", [False, True])
def test_small_matrices(tmp_path, shape, dtype, sparse):
    ds = moxi.Dataset(samples=[f"s{i}" for i in range(shape[0])])
    ds.add_matrix("m", np.zeros(shape, dtype=dtype), col_ids=[f"f{i}" for i in range(shape[1])])
    back = round_trip(ds, tmp_path, sparse=sparse).matrix()
    assert back.shape == shape
    assert back.values.dtype == dtype


@pytest.mark.parametrize("dtype", ["bool", "int8", "uint16", "int32", "uint64", "float32", "float64"])
@pytest.mark.parametrize("density", [0.02, 0.9])
@pytest.mark.parametrize("missing", [False, True])
@pytest.mark.parametrize("symmetric", [False, True])
def test_matrices(tmp_path, dtype, density, missing, symmetric):
    rng = np.random.default_rng(1)
    n = 40
    m = 40 if symmetric else 70
    v = (rng.integers(1, 100, (n, m)) * (rng.random((n, m)) < density)).astype(dtype)
    if dtype.startswith("float"):
        v[v > 50] += np.array(0.5, dtype)
        v[3, 5] = np.nan
    if missing:
        v = np.ma.masked_array(v, mask=rng.random((n, m)) < 0.03)
    ids = [f"s{i}" for i in range(n)]
    ds = moxi.Dataset(samples=ids)
    if symmetric:
        r, c = np.tril_indices(n)
        v[c, r] = v[r, c]
        ds.add_matrix("m", v, "samples")
    else:
        ds.add_matrix("m", v, col_ids=[f"f{i}" for i in range(m)])
    assert ds.matrix().symmetric == symmetric
    path = tmp_path / "m.moxi"
    moxi.write(ds, path, chunk_entries=333)
    layout = moxi.info(path).matrices[0].layout
    host = {"b": "bool", "i": "int64", "u": "int64", "f": "float64"}[np.dtype(dtype).kind]
    if density > 0.5 or dtype.startswith("float"):
        assert layout == ("dense" if density > 0.5 else "sparse")
    want = np.ma.masked_array(v, mask=np.ma.getmaskarray(v))
    got = moxi.read_matrix(path)
    assert got.values.dtype == host
    assert moxi.read_matrix(path, float32=True).values.dtype == (dtype if dtype == "float32" else host)
    np.testing.assert_array_equal(np.ma.getmaskarray(got.values), want.mask)
    np.testing.assert_array_equal(np.ma.filled(got.values, 1), want.filled(1))

    if layout == "sparse":
        s = moxi.read_matrix(path, sparse=True)
        assert isinstance(s.values, moxi.CSR) == (missing or not HAS_SCIPY)
        assert s.values.dtype == host
        full = s.values.toarray()
        np.testing.assert_array_equal(np.ma.getmaskarray(full), want.mask)
        np.testing.assert_array_equal(np.ma.filled(full, 1), want.filled(1))
        # and writing the compressed rows gives the same file as the full matrix
        a = moxi.write(ds, tmp_path / "a.moxi", file_written=FIXED)
        ds.matrices["m"].values = moxi.read_matrix(path, sparse=True, float32=True).values
        assert moxi.write(ds, tmp_path / "b.moxi", file_written=FIXED) == a


@pytest.mark.skipif(not HAS_SCIPY, reason="no SciPy")
def test_scipy(tmp_path):
    import scipy.sparse as sp

    v = np.zeros((30, 40))
    v[2, 3], v[2, 1], v[20, 39] = 5, 1.5, 7
    rows, cols = np.nonzero(v)
    # entries out of order, a duplicate and an explicit zero
    coo = sp.coo_array((np.r_[v[rows, cols][::-1], 1, -1, 0], (np.r_[rows[::-1], 9, 9, 8], np.r_[cols[::-1], 9, 9, 8])), shape=v.shape)
    ids, fs = [f"s{i}" for i in range(30)], [f"f{i}" for i in range(40)]
    for m in (coo, coo.tocsc(), sp.csr_matrix(coo)):
        ds = moxi.Dataset(samples=ids)
        ds.add_matrix("m", m, col_ids=fs)
        path = tmp_path / "s.moxi"
        moxi.write(ds, path)
        back = moxi.read_matrix(path, sparse=True).values
        assert isinstance(back, sp.csr_array) and back.nnz == 3
        np.testing.assert_array_equal(back.toarray(), v)
    c = moxi.CSR(np.ma.masked_array([1, 2], mask=[False, True]), [0, 1], [0, 1, 2], (2, 2))
    assert np.isnan(c.to_scipy().toarray()[1, 1])
    assert c.to_scipy(missing=-1).toarray()[1, 1] == -1


@pytest.mark.parametrize("dtype", ["bool", "int64", "float64"])
def test_implicit_missing(tmp_path, dtype):
    rng = np.random.default_rng(3)
    data = rng.integers(0, 3, (20, 30)).astype(dtype)
    mask = rng.random((20, 30)) < 0.95
    data[mask] = 0
    names = [f"s{i}" for i in range(20)]
    ds = moxi.Dataset(samples=names)
    ds.add_matrix("m", np.ma.masked_array(data, mask), col_ids=[f"p{i}" for i in range(30)])
    path = tmp_path / "m.moxi"
    hash = moxi.write(ds, path, file_written=FIXED)
    info = moxi.info(path).matrices[0]
    n = int((~mask).sum())
    assert (info.layout, info.implicit, info.n_stored) == ("sparse", "missing", n)  # nobody asked for it
    assert "sparse, implicit missing" in repr(moxi.info(path))

    # an array has its missing cells masked, however the file stores them
    got = moxi.read_matrix(path)
    assert got.implicit == "zero"
    np.testing.assert_array_equal(np.ma.getmaskarray(got.values), mask)
    np.testing.assert_array_equal(got.values.filled(0), data)

    # compressed rows are those of the file: what is not in them counts as zero, and
    # `implicit` says that it is missing
    s = moxi.read_matrix(path, sparse=True)
    assert s.implicit == "missing" and "implicit missing" in repr(s)
    assert isinstance(s.values, moxi.CSR) != HAS_SCIPY
    assert s.values.nnz == n
    np.testing.assert_array_equal(np.asarray(s.values.toarray()), data)
    some = moxi.read_matrix(path, rows=["s9", "s2"], sparse=True)
    assert some.implicit == "missing" and some.values.nnz == (~mask[[9, 2]]).sum()
    if HAS_PANDAS:
        assert s.to_dataframe().isna().to_numpy().tolist() == mask.tolist()

    # and all of it can be written again
    for sparse in (False, True):
        assert moxi.write(moxi.read(path, sparse=sparse), tmp_path / "b.moxi", file_written=FIXED) == hash
    ds = moxi.Dataset(samples=names)
    ds.add_matrix("m", s.values, col_ids=s.col_ids, implicit="missing")
    assert ds.matrix().implicit == "missing"
    assert moxi.write(ds, tmp_path / "b.moxi", file_written=FIXED) == hash

    ds.matrices["m"].implicit = "none"
    with pytest.raises(moxi.UsageError, match="`implicit` must be"):
        moxi.write(ds, tmp_path / "z.moxi")
    with pytest.raises(moxi.UsageError, match="`implicit` must be"):
        ds.add_matrix("n", s.values, "m", implicit=0)
    with pytest.raises(moxi.UsageError, match="cells that are not stored"):
        ds.add_matrix("n", data, "m", implicit="missing")


def test_zeros_never_become_missing(tmp_path):
    """A sparse matrix marks a missing cell by a stored zero, so a zero of the input is not stored."""
    ds = moxi.Dataset(samples=[f"s{i}" for i in range(10)])
    data = np.ma.masked_array([1.5, 0.0, 0.0, -0.0, 2.0], mask=[False, False, True, False, False])
    ds.add_matrix("m", moxi.CSR(data, [1, 2, 3, 4, 0], [0, 4, 5] + [5] * 8, (10, 9)), col_ids=list("abcdefghi"))
    if HAS_SCIPY:
        import scipy.sparse as sp
        ds.add_matrix("zeros", sp.csr_array((np.zeros(3), ([0, 1, 2], [0, 1, 2])), shape=(10, 9)), "m")
        nans = sp.csr_array((np.array([np.nan, 0, 3]), ([0, 1, 2], [0, 1, 2])), shape=(10, 9))
        ds.add_matrix("nan", nans, "m")
    moxi.write(ds, tmp_path / "m.moxi")
    for sparse in (False, True):
        got = moxi.read(tmp_path / "m.moxi", sparse=sparse).matrices
        full = {k: m.values if isinstance(m.values, np.ndarray) else expand(m.values, m.implicit) for k, m in got.items()}
        v = full["m"]
        assert np.argwhere(np.ma.getmaskarray(v)).tolist() == [[0, 3]]
        assert v.filled(9)[0].tolist() == [0, 1.5, 0, 9, 0, 0, 0, 0, 0] and np.signbit(v.data[0, 4]) and not np.signbit(v.data[0, 2])
        if HAS_SCIPY:
            assert not np.ma.getmaskarray(full["zeros"]).any() and not full["zeros"].any()
            assert not np.ma.getmaskarray(full["nan"]).any() and np.isnan(full["nan"][0, 0]) and full["nan"][2, 2] == 3
    assert [m.n_stored for m in moxi.info(tmp_path / "m.moxi").matrices] == [4, 0, 2][:len(ds.matrices)]
    assert {m.implicit for m in moxi.info(tmp_path / "m.moxi").matrices} == {"zero"}


def test_implicit_missing_is_symmetric_or_not():
    ds = moxi.Dataset(samples=["a", "b", "c"])
    one = moxi.CSR([0], [1], [0, 1, 1, 1], (3, 3))  # a zero whose mirror image is not stored
    assert ds.add_matrix("zero", one, "samples").symmetric
    assert not ds.add_matrix("missing", one, "samples", implicit="missing").symmetric
    two = moxi.CSR([0, 0], [1, 0], [0, 1, 2, 2], (3, 3))
    assert ds.add_matrix("both", two, "samples", implicit="missing").symmetric


def test_three_ways():
    """One matrix stored as dense, without its zeros and without its missing cells."""
    path = os.path.join(TESTDATA, "valid", "three_ways.moxi")
    assert [(m.layout, m.implicit) for m in moxi.info(path).matrices] == [
        ("dense", None), ("sparse", "zero"), ("sparse", "missing")] * 2
    for sparse in (False, True):
        m = list(moxi.read(path, sparse=sparse).matrices.values())
        full = [x.values if isinstance(x.values, np.ndarray) else expand(x.values, x.implicit) for x in m]
        for k in (0, 3):
            for other in full[k + 1:k + 3]:
                assert np.ma.getmaskarray(full[k]).any()
                np.testing.assert_array_equal(np.ma.getmaskarray(other), np.ma.getmaskarray(full[k]))
                np.testing.assert_array_equal(np.ma.filled(other, 0), np.ma.filled(full[k], 0))


def test_csr_checks():
    good = ([1, 2, 3], [0, 2, 1], [0, 2, 3], (2, 3))
    moxi.CSR(*good).check()
    for bad in [([1, 2, 3], [2, 0, 1], [0, 2, 3], (2, 3)), ([1, 2, 3], [0, 3, 1], [0, 2, 3], (2, 3)),
                ([1, 2, 3], [0, 0, 1], [0, 2, 3], (2, 3)), ([1, 2, 3], [0, 2, 1], [0, 2, 2], (2, 3)),
                ([1, 2, 3], [0, 2, 1], [0, 4, 3], (2, 3)), ([1, 2, 3], [0, -2, 1], [0, 2, 3], (2, 3)),
                ([1, 2, 3], [0, 2, 1], [0, 2, 3], (3, 3)), ([1, 2], [0, 2, 1], [0, 2, 3], (2, 3))]:
        with pytest.raises(moxi.MoxiError):
            moxi.CSR(*bad).check()
    moxi.CSR([5, 6], [2, 0], [0, 0, 1, 1, 2, 2], (5, 3)).check()  # empty rows between


def test_what_the_writer_chooses(tmp_path):
    def stored(values, **kw):
        ds = moxi.Dataset(samples=["a", "b"])
        ds.add_matrix("m", np.array(values), col_ids=["x", "y"][:np.array(values).shape[1]], **kw)
        path = tmp_path / "t.moxi"
        moxi.write(ds, path)
        return moxi.info(path).matrices[0].type

    assert stored([[1, 2], [3, 4]]) == "uint8"
    assert stored([[1, 2], [3, 256]]) == "uint16"
    assert stored([[-1, 2], [3, 127]]) == "int8"
    assert stored([[-1, 2], [3, 128]]) == "int16"
    assert stored([[1.0, 2], [3, 4]]) == "float64"
    assert stored([[1.0, 2], [3, 4]], type="integer") == "uint8"
    assert stored([[1.0, 2], [3, -0.0]]) == "float64"
    assert stored([[1.0, 2], [3, np.nan]]) == "float64"
    assert stored(np.array([[1.5, 2]] * 2, np.float32)) == "float32"
    assert stored(np.array([[1.5, 2]] * 2, np.float16)) == "float32"
    assert stored([[2.0 ** 63, 2]] * 2, type="integer") == "uint64"
    assert stored([[-1, 2.0 ** 62]] * 2, type="integer") == "int64"
    for bad in ([[2.0 ** 64, 2]] * 2, [[2.0 ** 63, -1]] * 2, [[1, 0.5]] * 2, [[1, np.nan]] * 2, [[1, -0.0]] * 2):
        with pytest.raises(moxi.MoxiError, match="cannot hold"):
            stored(bad, type="integer")
    assert stored([[1, 2], [3, 4]], type="float64") == "float64"
    assert stored(np.array([[1, 2], [3, 4]], ">i4")) == "uint8"

    assert stored(np.array([[1, 2], [3, 4]], np.int32), type="float32") == "float32"

    # the values decide, also after a change
    ds = moxi.Dataset(samples=["a", "b"])
    ds.add_matrix("m", np.array([[1, 2], [3, 4]]), col_ids=["x", "y"])
    ds.matrices["m"].values = ds.matrices["m"].values / 3
    assert round_trip(ds, tmp_path).matrix().values.dtype == np.float64


def test_python_values(tmp_path):
    utc = datetime.timezone.utc
    east = datetime.timezone(datetime.timedelta(hours=-5))
    ds = moxi.Dataset(samples=moxi.Axis(["a", "b", "c"], {
        "ints": [31, None, 5], "floats": [1, 2.5, float("nan")], "words": ("x", None, ""), "flags": [True, None, False],
        "days": [datetime.date(2020, 1, 2), None, datetime.date(1900, 1, 1)],
        "times": [datetime.datetime(2020, 1, 1, 12, tzinfo=east), datetime.datetime(2020, 1, 1, 12), None],
        "lists": [[1, 2], [], None], "huge": [2 ** 63, 0, 1],
        "fixed": np.array(["ab", "c", ""]), "nano": np.array([1500, -1, 0], "M8[ns]"), "half": np.array([0.5, 1, 2], np.float16),
        "text_nan": np.array(["x", float("nan"), "y"], dtype=object),
        "swapped": np.array([1, 2, 3], np.dtype("i4").newbyteorder())}))
    f = round_trip(ds, tmp_path).samples.fields
    assert f["ints"].dtype == np.int64 and f["ints"].tolist() == [31, None, 5]
    assert f["floats"].dtype == np.float64 and not isinstance(f["floats"], np.ma.MaskedArray) and np.isnan(f["floats"][2])
    assert f["words"].tolist() == ["x", None, ""]
    assert f["flags"].tolist() == [True, None, False]
    assert f["days"].astype(str).tolist() == ["2020-01-02", "NaT", "1900-01-01"]
    assert f["times"].astype(str).tolist() == ["2020-01-01T17:00:00.000000", "2020-01-01T12:00:00.000000", "NaT"]
    assert [None if v is None else v.tolist() for v in f["lists"]] == [[1, 2], [], None]
    assert f["huge"].dtype == np.uint64
    assert f["fixed"].tolist() == ["ab", "c", ""]
    assert f["nano"].astype(int).tolist() == [1, -1, 0]
    assert f["half"].dtype == np.float64
    assert round_trip(ds, tmp_path, float32=True).samples.fields["half"].dtype == np.float32
    assert f["text_nan"].tolist() == ["x", None, "y"]
    assert f["swapped"].tolist() == [1, 2, 3]
    assert round_trip(ds, tmp_path, file_written=datetime.datetime(2020, 1, 1, tzinfo=utc)).attributes["file_written"] == \
        np.datetime64("2020-01-01")


@pytest.mark.skipif(not hasattr(np, "dtypes") or not hasattr(np.dtypes, "StringDType"), reason="old NumPy")
def test_numpy_strings(tmp_path):
    T = np.dtypes.StringDType
    ds = moxi.Dataset(samples=moxi.Axis(np.array(["a", "b"], dtype=T()), {"x": np.array(["u", None], dtype=T(na_object=None))}))
    assert round_trip(ds, tmp_path).samples.fields["x"].tolist() == ["u", None]


def test_same_input_same_bytes(tmp_path):
    a = moxi.write(full_dataset(), tmp_path / "a.moxi", file_written=FIXED)
    assert moxi.write(full_dataset(), tmp_path / "b.moxi", file_written=FIXED) == a
    assert (tmp_path / "a.moxi").read_bytes() == (tmp_path / "b.moxi").read_bytes()
    assert moxi.write(full_dataset(), tmp_path / "b.moxi") != a  # the current time
    now = np.datetime64(datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None))
    info = moxi.info(tmp_path / "b.moxi")
    assert abs(info.attributes["file_written"] - now) < np.timedelta64(1, "m")
    assert info.attributes["file_writer"].startswith(f"moxi-python {moxi.__version__} (moxi-c ")


def test_file_names(tmp_path):
    ds = moxi.Dataset(samples=["a"])
    name = tmp_path / f"d\u00e9j\u00e0 vu {CLEF}.moxi"
    moxi.write(ds, name)
    moxi.validate(str(name))
    moxi.validate(os.fsencode(name))
    assert moxi.info(name).path == str(name)


def test_buffers_outlive_the_file(tmp_path):
    path = tmp_path / "x.moxi"
    moxi.write(full_dataset(), path)
    m = moxi.read_matrix(path, "coordinates")
    path.unlink()  # it is not kept open
    assert m.values.sum() == 66
    m.values[0, 0] = 1  # the array can be written to


def some_matrices():
    """Matrices in every order of memory, whole and compressed, with and without
    missing cells."""
    rng = np.random.default_rng(3)
    for dtype in ("bool", "int8", "int32", "int64", "uint16", "uint64", "float32", "float64"):
        for few in (False, True):
            a = rng.integers(0, 100, (9, 7)).astype(dtype)
            a[rng.random(a.shape) < (0.8 if few else 0.1)] = 0
            for m in (a, np.ma.masked_array(np.where(a == 3, 0, a).astype(dtype), mask=rng.random(a.shape) < 0.1)):
                yield f"{dtype} {few}", m


def test_order_in_memory(tmp_path):
    """The bytes of a file do not depend on how the cells lie in memory."""
    path = tmp_path / "x.moxi"

    def written(values, **options):
        ds = moxi.Dataset(samples=[f"s{i}" for i in range(9)])
        ds.add_matrix("m", values, col_ids=[f"f{i}" for i in range(7)])
        return moxi.write(ds, path, file_written=FIXED, **options)

    for what, a in some_matrices():
        wide = np.ma.zeros((18, 21), a.dtype) if isinstance(a, np.ma.MaskedArray) else np.zeros((18, 21), a.dtype)
        wide[::2, ::3] = a
        ptr = np.concatenate([[0], np.cumsum((np.ma.getmaskarray(a) | (np.ma.getdata(a) != 0)).sum(axis=1))])
        rows, cols = np.nonzero(np.ma.getmaskarray(a) | (np.ma.getdata(a) != 0))
        same = [np.asfortranarray(a) if not isinstance(a, np.ma.MaskedArray) else
                np.ma.masked_array(np.asfortranarray(a.data), mask=np.array(a.mask)), wide[::2, ::3]]
        for index in (np.int32, np.int64, np.uint32):
            same.append(moxi.CSR(a[rows, cols], cols.astype(index), ptr.astype(index), a.shape))
        if a.dtype.itemsize > 1:
            same.append(a.astype(a.dtype.newbyteorder()))
        for options in ({}, {"chunk_entries": 10}):
            want = written(a, **options)
            assert [written(v, **options) for v in same] == [want] * len(same), what


@pytest.mark.parametrize("sparse", [False, True])
def test_some_rows(tmp_path, sparse):
    path = tmp_path / "x.moxi"
    ids = [f"s{i}" for i in range(9)]
    why = moxi.Enum([-1, 0] + [-1] * 7, ["lost"])
    for what, a in some_matrices():
        ds = moxi.Dataset(samples=ids)
        ds.add_matrix("m", a, col_ids=[f"f{i}" for i in range(7)], row_fields={"run": lists("a", None, *"cdefghi")},
                      row_field_info={"run": moxi.FieldInfo(reason=why)})
        moxi.write(ds, path, chunk_entries=20)
        whole = moxi.read_matrix(path, pandas=False)
        for rows, at in ((slice(2, 5), [2, 3, 4]), (slice(None, None, 3), [0, 3, 6]), ([8, 1], [8, 1]), (["s4", "s1"], [4, 1]), (3, [3]),
                         (range(9), list(range(9))), ([], []), (slice(4, 4), []), (np.array([1, 1]), [1, 1])):
            m = moxi.read_matrix(path, rows=rows, sparse=sparse, pandas=False)
            values = m.values.toarray() if not isinstance(m.values, np.ndarray) else m.values
            assert values.tolist() == whole.values[at].tolist(), (what, rows)
            assert m.values.dtype == whole.values.dtype and m.values.shape == (len(at), 7)
            assert m.row_ids.tolist() == [ids[i] for i in at] and m.col_ids.tolist() == whole.col_ids.tolist()
            assert m.row_fields["run"].tolist() == whole.row_fields["run"][at].tolist()
            assert list(m.row_field_info["run"].reason) == ["lost" if i == 1 else None for i in at]
    for rows in ([9], [-1], ["s9"], [1.5], ["s1", 2], [True]):
        with pytest.raises(moxi.UsageError, match="row"):
            moxi.read_matrix(path, rows=rows)


def test_some_rows_of_a_symmetric_matrix(tmp_path):
    path = tmp_path / "x.moxi"
    d = np.array([[0, 1, 0, 0], [1, 5, 0, 2 ** 60 + 1], [0, 0, 7, 3], [0, 2 ** 60 + 1, 3, 0]])
    ds = moxi.Dataset(samples=list("abcd"))
    ds.add_matrix("d", d, "samples")
    moxi.write(ds, path, chunk_entries=3)
    assert moxi.read_matrix(path).symmetric
    for sparse in (False, True):
        for rows in ([0], [1, 2], [2, 3], [3, 0]):
            m = moxi.read_matrix(path, rows=rows, sparse=sparse)
            assert not m.symmetric
            assert m.values.toarray().tolist() == d[rows].tolist() if not isinstance(m.values, np.ndarray) else m.values.tolist() == d[rows].tolist()
        assert moxi.read_matrix(path, rows=slice(None), sparse=sparse).symmetric


@pytest.mark.skipif(not HMP50.exists(), reason="no sample file")
def test_sample_file():
    x = moxi.read(HMP50, pandas=False)
    assert x.samples.ids[:3].tolist() == ["HMP01", "HMP02", "HMP03"]
    assert x.matrix().values[:3, 1].tolist() == [1083, 543, 301]
    assert x.samples.fields["Age"][:2].tolist() == [22, 24]
    assert masked([1, 2], int).tolist() == [1, None]
    assert lists("a").tolist() == ["a"]
