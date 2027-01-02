"""Metadata as DataFrames."""

import datetime

import numpy as np
import pytest

import moxi
from helper import FIXED, SAMPLES, full_dataset, lists, plain, round_trip

pd = pytest.importorskip("pandas")


def test_types(tmp_path):
    ds = round_trip(full_dataset(), tmp_path, pandas=True)
    f, info = ds.samples.fields, ds.samples.field_info
    assert isinstance(f, pd.DataFrame)
    assert list(f.index) == SAMPLES
    types = {name: str(f[name].dtype) for name in f}
    assert types["flag"] == "boolean"
    for t in ("int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "large"):
        assert types[t] == "Int64"
    assert types["uint64"] == "UInt64"  # it holds 2^64 - 1
    assert (types["float32"], types["float64"], types["whole"], types["wide"]) == ("Float64", "Float64", "float64", "int64")
    assert types["group"] == types["dose"] == "category"
    assert f["dose"].cat.ordered and list(f["group"].cat.categories) == ["b", "a", "unused"]
    assert types["day"] == "datetime64[s]" and types["moment"] == "datetime64[us]"
    assert info["day"].type == "date" and info["numbers"].type == ("list", "integer") and "wide" not in info
    assert (info["twin"].ref, info["best"].ref) == ("samples", "asv")
    assert f["text"].isna().tolist() == [False, True, False, False, False, False]
    assert f["na_text"].isna().tolist() == [False, True, False, True, False, False]
    assert f["int64"].iloc[2] == 2 ** 63 - 1 and f["int64"].iloc[1] is pd.NA
    # a float column with missing values only has the usual type
    confidence = ds.axes["asv"].fields["Kingdom confidence"]
    assert str(confidence.dtype) == "float64" and confidence.isna().tolist() == [False, False, False, True, False]
    assert list(ds.history["tool"].isna()) == [False, True]
    assert isinstance(ds.matrices["counts"].row_fields, pd.DataFrame)
    assert list(ds.matrices["counts"].row_fields.index) == list(ds.matrices["counts"].row_ids)
    assert isinstance(ds.hierarchy(), pd.DataFrame) and list(ds.hierarchy().columns) == ["Kingdom", "Phylum"]
    assert ds.matrices["counts"].col_fields["kept"].tolist() == [True, pd.NA, False, True, True]


def test_new_from_frames(tmp_path):
    counts = pd.DataFrame([[5, 0, 3], [0, 9, 1]], index=["s1", "s2"], columns=["asv1", "asv2", "asv3"])
    other = pd.DataFrame([[0.5], [np.nan]], index=["s3", "s1"], columns=["glucose"])
    features = pd.DataFrame({"Phylum": ["Bacillota", "Bacillota", None], "Genus": ["Blautia", None, None]}, index=counts.columns)
    samples = pd.DataFrame({
        "age": [31, np.nan, 5], "n": [1, 2, 3], "sex": pd.Categorical(["f", None, "m"]),
        "when": pd.to_datetime(["2020-01-01 12:00", None, "2021-01-01 00:00"]),
        "local": pd.to_datetime(["2020-01-01 12:00", None, "2021-01-01 00:00"]).tz_localize("America/New_York"),
        "opt": pd.array([1, None, 3], dtype="Int16"), "ok": pd.array([True, None, False], dtype="boolean"),
        "text": pd.array(["a", None, "b"], dtype="string"), "obj": [1, None, 3]}, index=["s1", "s2", "s3"])
    samples["obj"] = samples["obj"].astype(object)
    ds = moxi.Dataset({"asv": counts, "metabolite": other}, samples=samples, features={"asv": features},
                      taxonomy={"asv": ["Phylum", "Genus"]}, attributes={"title": "An example"})
    x = round_trip(ds, tmp_path)
    f = x.samples.fields
    assert f["age"].tolist() == [31, None, 5] and f["age"].dtype == np.float64
    assert f["n"].dtype == np.int64
    assert list(f["sex"]) == ["f", None, "m"]
    assert f["when"].astype(str).tolist() == ["2020-01-01T12:00:00.000000", "NaT", "2021-01-01T00:00:00.000000"]
    assert f["local"].astype(str).tolist() == ["2020-01-01T17:00:00.000000", "NaT", "2021-01-01T05:00:00.000000"]
    assert f["opt"].dtype == np.int64 and f["opt"].tolist() == [1, None, 3]
    assert f["ok"].tolist() == [True, None, False]
    assert f["text"].tolist() == ["a", None, "b"]
    assert f["obj"].tolist() == [1, None, 3]
    assert list(x.axes) == ["samples", "asv_cols", "metabolite_cols"]
    assert x.matrices["metabolite"].row_ids.tolist() == ["s3", "s1"]
    assert x.matrices["metabolite"].values[1, 0] is np.ma.masked  # NaN in a DataFrame is missing
    assert x.hierarchy()["Genus"].tolist() == ["Blautia", None, None]

    # without `samples` they are those of the matrices
    y = moxi.Dataset({"asv": counts, "metabolite": other})
    assert y.samples.ids.tolist() == ["s1", "s2", "s3"]
    one = moxi.Dataset(counts, features=features, taxonomy=["Phylum", "Genus"])
    assert (list(one.axes), list(one.matrices)) == (["samples", "features"], ["matrix"])
    pd.testing.assert_frame_equal(round_trip(one, tmp_path, pandas=True).matrix().to_dataframe(), counts, check_dtype=False)


def test_nan_and_missing(tmp_path):
    """NaN is a value in NumPy and missing in a DataFrame."""
    v = [1.0, np.nan]
    ds = moxi.Dataset(samples=moxi.Axis(["a", "b"], {"x": np.array(v)}))
    f = round_trip(ds, tmp_path, pandas=True).samples.fields
    assert str(f["x"].dtype) == "Float64" and f["x"].isna().tolist() == [False, False]
    assert np.isnan(round_trip(round_trip(ds, tmp_path, pandas=True), tmp_path).samples.fields["x"][1])
    ds = moxi.Dataset(samples=pd.DataFrame({"x": v}, index=["a", "b"]))
    f = round_trip(ds, tmp_path).samples.fields
    assert f["x"][1] is np.ma.masked


def test_change_a_column(tmp_path):
    """What FieldInfo says about a column that is replaced does no harm."""
    ds = round_trip(full_dataset(), tmp_path, pandas=True)
    f = ds.samples.fields
    f["day"] = ["a", "b", "c", "d", "e", "f"]
    f["twin"] = 0.5
    f["wide"] = pd.Categorical(list("xyzxyz"))
    f["moment"] = f["moment"].dt.normalize()
    ds.derive()
    x = round_trip(ds, tmp_path)
    assert x.samples.fields["day"].tolist() == list("abcdef")
    assert x.samples.fields["twin"].tolist() == [0.5] * 6
    assert x.samples.fields["moment"].dtype == np.dtype("M8[us]")
    assert len(x.attributes["derived_from"]) == 1


def test_errors(tmp_path):
    good = pd.DataFrame({"x": [1, 2]}, index=["a", "b"])

    def bad(match, frame):
        ds = moxi.Dataset(samples=good.copy())
        ds.samples.fields = frame
        with pytest.raises(moxi.MoxiError, match=match):
            moxi.write(ds, tmp_path / "x.moxi")

    bad("index", good.reset_index(drop=True))
    bad("index", good.iloc[::-1])
    bad("1 elements, not 2", good.iloc[:1])
    bad("categories must be strings", pd.DataFrame({"c": pd.Categorical([1, 2])}, index=["a", "b"]))
    bad("names of fields", pd.DataFrame({1: [1, 2]}, index=["a", "b"]))
    bad("same name", pd.concat([good, good], axis=1))
    bad("timedelta", pd.DataFrame({"c": pd.to_timedelta([1, 2])}, index=["a", "b"]))
    bad("Period", pd.DataFrame({"c": pd.period_range("2020", periods=2)}, index=["a", "b"]))
    bad("month or year", pd.DataFrame({"c": lists(np.datetime64("2020"), np.datetime64("2021"))}, index=["a", "b"])
        .assign(c=lambda d: pd.Series(lists(np.array(["2020"], "M8[Y]"), None), index=["a", "b"])))
    with pytest.raises(moxi.MoxiError, match="must be strings"):
        moxi.Dataset(samples=good.reset_index(drop=True))
    with pytest.raises(moxi.MoxiError, match="does not hold numbers"):
        moxi.Dataset(pd.DataFrame({"a": ["x", "y"]}, index=["s", "t"]))
    with pytest.raises(moxi.MoxiError, match="mixed"):
        moxi.Dataset(pd.DataFrame({"a": [1, 2], "b": [True, False]}, index=["s", "t"]))
    with pytest.raises(moxi.MoxiError, match="no number type"):
        moxi.Dataset(pd.DataFrame({"a": [2 ** 63 - 1, 0], "b": [0.5, 1]}, index=["s", "t"]))


def test_scalars_and_sequences(tmp_path):
    ds = moxi.Dataset(samples=["a"], attributes={
        "test:time": pd.Timestamp("2020-01-01 12:00", tz="UTC"), "test:never": pd.NaT, "test:na": pd.NA,
        "test:series": pd.Series([1, 2]), "data_owner": pd.Series(["x"]), "test:date": datetime.date(2020, 1, 1)})
    a = round_trip(ds, tmp_path, file_written=pd.Timestamp("2026-01-01", tz="UTC")).attributes
    assert a["test:time"] == np.datetime64("2020-01-01T12:00")
    assert a["test:never"] is None and a["test:na"] is None  # nothing says what they are
    assert a["test:series"].tolist() == [1, 2]
    assert a["data_owner"].tolist() == ["x"]
    assert a["file_written"] == np.datetime64("2026-01-01")


def test_choice(tmp_path):
    path = tmp_path / "x.moxi"
    moxi.write(full_dataset(), path, file_written=FIXED)
    assert isinstance(moxi.read(path).samples.fields, pd.DataFrame)
    assert isinstance(moxi.read(path, pandas=False).samples.fields, dict)
    assert isinstance(moxi.read_matrix(path).col_fields, pd.DataFrame)
    assert plain(moxi.read(path, pandas=False).matrices) == plain(moxi.read(path, pandas=False).matrices)


def test_to_dataframe(tmp_path):
    ds = round_trip(full_dataset(), tmp_path, sparse=True)
    f = ds.matrices["counts"].to_dataframe()
    assert np.isnan(f.loc["s1", "c"]) and f.loc["s1", "a"] == 70000
    assert ds.matrices["member"].to_dataframe().to_numpy().sum() == 3
    assert ds.matrices["member_na"].to_dataframe().loc["s\u00e93", "c"] is np.nan
