"""Everything that is written comes back as it was."""

import datetime
import os

import numpy as np
import pytest

import moxi
from helper import (
    CLEF, FIXED, HAS_PANDAS, HAS_SCIPY, HMP50, SAMPLES, STUDIES, full_dataset, lists, masked, plain, round_trip, sample_fields)

files = pytest.mark.parametrize("path", STUDIES, ids=lambda p: p.stem)


def test_every_type(tmp_path):
    ds = full_dataset()
    back = round_trip(ds, tmp_path)
    fields, was = back.samples.fields, sample_fields()
    assert list(fields) == list(was)
    # Without a single element, only FieldInfo.type says what a list is of.
    assert back.samples.field_info["empty"].type == ("list", "int32")
    assert was.pop("empty")[2].dtype == object and fields["empty"][2].dtype == np.int32 and fields["empty"][1] is None
    for name, v in was.items():
        assert plain(fields[name]) == plain(v), name
    assert np.signbit(fields["float64"][5]) and np.signbit(fields["float32"][5])


@pytest.mark.parametrize("pandas", [False, pytest.param(True, marks=pytest.mark.skipif(not HAS_PANDAS, reason="no pandas"))])
@pytest.mark.parametrize("sparse", [False, True])
@pytest.mark.parametrize("options", [{}, {"level": None}, {"level": 1, "chunk_entries": 1}, {"chunk_entries": 7}], ids=str)
def test_whole_dataset(tmp_path, pandas, sparse, options):
    first = round_trip(full_dataset(), tmp_path)
    again = round_trip(round_trip(first, tmp_path, pandas, sparse, **options), tmp_path)
    assert plain(again) == plain(first)
    if not options:
        assert again.sha256 == first.sha256


def test_parts(tmp_path):
    back = round_trip(full_dataset(), tmp_path)
    a = back.attributes
    assert a["test:int"] == 5 and type(a["test:int"]) is int
    assert a["test:true"] is True
    assert type(a["test:small"]) is np.int8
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
    assert m["counts"].type == "uint32" and m["counts"].values.dtype == np.uint32
    assert m["counts"].row_ids.tolist() == [SAMPLES[i] for i in (5, 0, 2, 3)]
    assert m["counts"].values[1, 0] == 70000 and m["counts"].values[1, 2] is np.ma.masked
    assert m["counts"].values.sum() == 70010
    v = m["intensity"].values
    assert v[1, 0] is np.ma.masked and np.isnan(v[2, 0]) and v[2, 0] is not np.ma.masked and np.signbit(v[3, 0])
    assert m["float32"].values.dtype == np.float32
    assert m["coordinates"].type == "float64"
    assert m["member"].values.dtype == bool and m["member"].values.sum() == 3
    assert m["distance"].symmetric and m["symmetric_part"].symmetric
    assert np.array_equal(m["distance"].values, m["distance"].values.T)
    assert m["symmetric_part"].values[2, 2] is np.ma.masked
    assert m["big"].values[2, 3] == 2 ** 64 - 1
    assert back.matrix() is m["counts"]

    t = back.tree(axis="asv")
    assert t.parent.dtype == np.uint32 and t.parent.tolist() == [5, 5, 6, 6, 8, 7, 7, 8]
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
    assert back.values.dtype == {"bool": "bool", "int64": "uint8", "float64": "uint8" if shape == (1, 1) else "float64"}[dtype]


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
        ds.add_matrix("m", v, "sample", type=dtype)
    else:
        ds.add_matrix("m", v, col_ids=[f"f{i}" for i in range(m)], type=dtype)
    assert ds.matrix().symmetric == symmetric
    path = tmp_path / "m.moxi"
    moxi.write(ds, path, chunk_entries=333)
    layout = moxi.info(path).matrices[0].layout
    if density > 0.5 or dtype != "bool":
        assert layout == ("dense" if density > 0.5 else "sparse")
    want = np.ma.masked_array(v, mask=np.ma.getmaskarray(v))
    got = moxi.read_matrix(path)
    assert got.values.dtype == dtype
    np.testing.assert_array_equal(np.ma.getmaskarray(got.values), want.mask)
    np.testing.assert_array_equal(np.ma.filled(got.values, 1), want.filled(1))

    if layout == "sparse":
        s = moxi.read_matrix(path, sparse=True)
        assert isinstance(s.values, moxi.CSR) == (missing or not HAS_SCIPY)
        assert s.values.dtype == dtype
        full = s.values.toarray()
        np.testing.assert_array_equal(np.ma.getmaskarray(full), want.mask)
        np.testing.assert_array_equal(np.ma.filled(full, 1), want.filled(1))
        # and writing the compressed rows gives the same file as the full matrix
        a = moxi.write(ds, tmp_path / "a.moxi", file_written=FIXED)
        ds.matrices["m"].values = s.values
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
    assert stored([[1.0, 2], [3, 4]]) == "uint8"
    assert stored([[1.0, 2], [3, -0.0]]) == "float64"
    assert stored([[1.0, 2], [3, np.nan]]) == "float64"
    assert stored(np.array([[1.5, 2]] * 2, np.float32)) == "float32"
    assert stored(np.array([[1.5, 2]] * 2, np.float16)) == "float32"
    assert stored([[2.0 ** 63, 2]] * 2) == "uint64"
    assert stored([[2.0 ** 64, 2]] * 2) == "float64"
    assert stored([[1, 2], [3, 4]], type="int32") == "int32"
    assert stored([[1, 2], [3, 4]], type="float64") == "float64"
    assert stored(np.array([[1, 2], [3, 4]], ">i4")) == "uint8"

    # a type that no longer fits is dropped
    ds = moxi.Dataset(samples=["a", "b"])
    ds.add_matrix("m", np.array([[1, 2], [3, 4]]), col_ids=["x", "y"], type="uint8")
    ds.matrices["m"].values = ds.matrices["m"].values / 3
    assert round_trip(ds, tmp_path).matrix().type == "float64"


def test_python_values(tmp_path):
    utc = datetime.timezone.utc
    east = datetime.timezone(datetime.timedelta(hours=-5))
    ds = moxi.Dataset(samples=moxi.Axis(["a", "b", "c"], {
        "ints": [31, None, 5], "floats": [1, 2.5, float("nan")], "words": ("x", None, ""), "flags": [True, None, False],
        "days": [datetime.date(2020, 1, 2), None, datetime.date(1900, 1, 1)],
        "times": [datetime.datetime(2020, 1, 1, 12, tzinfo=east), datetime.datetime(2020, 1, 1, 12), None],
        "lists": [[1, 2], [], None], "deep": [[["x"], []], None, []], "huge": [2 ** 63, 0, 1],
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
    assert f["deep"][0][0].tolist() == ["x"] and f["deep"][1] is None
    assert f["huge"].dtype == np.uint64
    assert f["fixed"].tolist() == ["ab", "c", ""]
    assert f["nano"].astype(int).tolist() == [1, -1, 0]
    assert f["half"].dtype == np.float32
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


@pytest.mark.skipif(not HMP50.exists(), reason="no sample file")
def test_sample_file():
    x = moxi.read(HMP50, pandas=False)
    assert x.samples.ids[:3].tolist() == ["HMP01", "HMP02", "HMP03"]
    assert x.matrix().values[:3, 1].tolist() == [1083, 543, 301]
    assert x.samples.fields["Age"][:2].tolist() == [22, 24]
    assert masked([1, 2], int).tolist() == [1, None]
    assert lists("a").tolist() == ["a"]
