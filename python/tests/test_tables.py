"""Subjects, other tables and the structural keys (sections D8.1, D15.3 and U7.2 of the specification)."""

import numpy as np
import pytest

import moxi
from helper import FIXED, HAS_PANDAS, lists, masked, round_trip

DAY = np.datetime64("2026-01-05", "D")
KEYS = {"subject": "subject", "time": "date"}


def study(**options):
    """Three samples of two subjects, and one that is of nobody."""
    return moxi.Dataset(
        samples=moxi.Axis(["s1", "s2", "s3", "s4"], {
            "subject": ["anna", "anna", "ben", None], "date": DAY + np.array([0, 30, 1, 2], "m8[D]")}),
        keys=KEYS, **options)


def with_tables():
    ds = study(subjects=moxi.Axis(["ben", "anna", "carl"], {"sex": ["m", "f", None]}))
    ds.add_axis("drug", ["D1", "D2"], fields={"class": ["antibiotic", None]}, feature=False)
    ds.add_axis("medication", ["M1", "M2", "M3"], feature=False, fields={
        "subject": ["anna", "ben", "anna"], "drug": ds.ref(["D2", "D1", None], "drug"),
        "date": DAY - np.arange(1, 4).astype("m8[D]"), "dose": [0.5, 250, 1]})
    return ds


def test_round_trip(tmp_path):
    ds = with_tables()
    features = {"sample": False, "subject": False, "drug": False, "medication": False}
    assert {n: a.feature for n, a in ds.axes.items()} == features
    assert ds.get_keys() == KEYS and ds.get_keys("drug") == {} and ds.get_keys("medication") == KEYS
    assert "keys: subject = subject, time = date" in repr(ds) and "more attribute" not in repr(ds)
    out = round_trip(ds, tmp_path)
    assert out.version == "0.3" and {n: a.feature for n, a in out.axes.items()} == features
    assert out.attributes["subject_key"] == "subject" and out.get_keys("medication") == KEYS
    assert out.samples.fields["subject"] == moxi.Ref([1, 1, 0, -1], "subject")
    assert out.axes["medication"].fields["drug"] == moxi.Ref([1, 0, -1], "drug")
    for x in (ds, out):
        assert list(x.table()["subject"]) == ["anna", "anna", "ben", None]
        assert list(x.table("medication")["drug"]) == ["D2", "D1", None]
        assert list(x.table("subject")["sex"]) == ["m", "f", None]
    assert round_trip(out, tmp_path).samples.fields["subject"] == out.samples.fields["subject"]
    assert [a.feature for a in moxi.info(tmp_path / "round_trip.moxi").axes] == [False] * 4


def test_subjects_are_made(tmp_path):
    ds = study()
    assert list(ds.axes) == ["sample", "subject"] and ds.axes["subject"].ids.tolist() == ["anna", "ben"]
    ds.add_axis("symptom", ["y1", "y2"], feature=False, fields={"subject": moxi.Enum.from_strings(["carl", "ben"]), "date": np.array([DAY, DAY])})
    assert ds.axes["subject"].ids.tolist() == ["anna", "ben", "carl"]  # as long as it has nothing else
    assert list(round_trip(ds, tmp_path).table("symptom")["subject"]) == ["carl", "ben"]
    ds.axes["subject"].fields["age"] = [1, 2, 3]
    with pytest.raises(moxi.UsageError, match="'dora' is not on the axis 'subject'"):
        ds.add_axis("more", ["1"], feature=False, fields={"subject": ["dora"], "date": [DAY]})
    assert "more" not in ds.axes


def test_numbers_are_identifiers(tmp_path):
    ds = moxi.Dataset(samples=moxi.Axis(["a", "b", "c"], {"who": masked([100000, 0, 7], np.int64)}))
    ds.attributes["subject_key"] = "who"  # seen when it is written, and the dataset stays as it is
    out = round_trip(ds, tmp_path)
    assert list(ds.axes) == ["sample"] and ds.samples.fields["who"].dtype == np.int64
    assert out.axes["subject"].ids.tolist() == ["100000", "7"] and list(out.table()["who"]) == ["100000", None, "7"]
    ds.samples.fields["who"] = [3.0, 4.0, 3.0]
    assert list(round_trip(ds, tmp_path).table()["who"]) == ["3", "4", "3"]
    ds.set_keys({})
    assert ds.attributes == {} and list(round_trip(ds, tmp_path).axes) == ["sample"]
    ds.samples.fields["who"] = [3.5, 4.0, 3.0]
    with pytest.raises(moxi.UsageError, match="whole numbers"):
        ds.set_keys({"subject": "who"})
    assert ds.attributes == {}


def test_next_to_features(tmp_path):
    ds = moxi.Dataset(np.arange(4).reshape(2, 2), samples=moxi.Axis(["a", "b"], {"subject": ["x", "y"]}), features=["f", "g"],
                      attributes={"subject_key": "subject", "title": "t"}, subjects=["y", "x"])
    assert list(ds.axes) == ["sample", "feature", "subject"]
    assert round_trip(ds, tmp_path).samples.fields["subject"] == moxi.Ref([1, 0], "subject")


def test_two_axes_of_subjects(tmp_path):
    ds = study()
    ds.add_axis("site", ["pond"], feature=False)
    ds.add_axis("rain", ["r1"], feature=False, fields={"subject": ds.ref(["pond"], "site"), "date": [DAY]})
    assert list(round_trip(ds, tmp_path).table("rain")["subject"]) == ["pond"]
    with pytest.raises(moxi.UsageError, match="several axes of subjects"):
        ds.add_axis("snow", ["1"], feature=False, fields={"subject": ["pond"], "date": [DAY]})
    ds.add_axis("snow", ["1"], feature=False, fields={"subject": ["pond"], "date": [DAY]}, field_info={"subject": moxi.FieldInfo(ref="site")})
    assert list(round_trip(ds, tmp_path).table("snow")["subject"]) == ["pond"]


def test_subjects_on_an_axis_of_another_name(tmp_path):
    ds = moxi.Dataset(samples=["s1", "s2"])
    ds.add_axis("person", ["anna", "ben"], feature=False)
    ds.samples.fields["subject"] = ds.ref(["ben", None], "person")
    ds.set_keys({"subject": "subject"})
    ds.add_axis("visit", ["v1", "v2"], feature=False, fields={"subject": ["ben", "carl"]})
    assert list(ds.axes) == ["sample", "person", "visit"] and ds.axes["person"].ids.tolist() == ["anna", "ben", "carl"]
    out = round_trip(ds, tmp_path)
    out.add_axis("stay", ["h1"], feature=False, fields={"subject": ["anna"]})
    assert list(round_trip(out, tmp_path).table("stay")["subject"]) == ["anna"]


def test_subjects_and_batches_on_any_axis(tmp_path):
    ds = moxi.Dataset(np.arange(4).reshape(2, 2), samples=["a", "b"], features=["f", "g"])
    ds.samples.fields = {"strain": ds.ref(["g", None], "feature"), "first": ds.ref(["a", "a"], "sample")}
    ds.set_keys({"subject": "strain", "batch": "first"})
    out = round_trip(ds, tmp_path)
    assert list(out.table()["strain"]) == ["g", None] and list(out.table()["first"]) == ["a", "a"]
    assert [a.feature for a in out.axes.values()] == [False, True]


def test_keys_of_an_axis(tmp_path):
    ds = study()
    ds.add_axis("stay", ["h1"], feature=False, keys={"subject": "patient", "time": "from"}, fields={
        "patient": ["ben"], "subject": ["knee"], "from": np.array([FIXED]), "of": ds.ref(["s2"], "sample")})
    out = round_trip(ds, tmp_path)
    assert out.get_keys("stay") == {"subject": "patient", "time": "from"} and out.get_keys() == KEYS
    table = out.table("stay")
    assert [list(table[n]) for n in ("patient", "subject", "of")] == [["ben"], ["knee"], ["s2"]]


def test_an_axis_without_the_keys(tmp_path):
    ds = study()
    part = {"subject": ["knee", None], "date": ["1928", "x"], "p": [0.5, 1.0]}
    ds.add_axis("result", ["r1", "r2"], feature=False, fields=dict(part), keys={"subject": None, "time": None})
    subjects = list(ds.axes["subject"].ids)
    out = round_trip(ds, tmp_path)
    assert out.get_keys("result") == {} and out.get_keys("sample") == KEYS and list(out.axes["subject"].ids) == subjects
    assert out.axes["result"].attributes == {"subject_key": None, "time_key": None}
    table = out.table("result")
    assert [[None if v is None or v != v else v for v in table[n]] for n in part] == list(part.values())
    again = round_trip(out, tmp_path)
    assert again.get_keys("result") == {} and again.axes["result"].attributes == out.axes["result"].attributes
    ds.set_keys({"subject": None}, "result")  # the time of the file holds again, and is text here
    with pytest.raises(moxi.UsageError, match="times are dates"):
        moxi.write(ds, tmp_path / "x.moxi")
    with pytest.raises(moxi.UsageError, match="name of one column$"):
        ds.set_keys({"subject": None})
    path = tmp_path / "study.moxi"
    moxi.write(study(), path)
    moxi.add_axis(path, "result", ["r1", "r2"], feature=False, fields=dict(part), keys={"subject": None, "time": None})
    assert moxi.read(path).get_keys("result") == {}
    ds = study()
    ds.attributes["subject_key"] = None  # of the dataset: no key
    assert round_trip(ds, tmp_path).get_keys() == {"time": "date"}


def test_batches(tmp_path):
    def study(run, **more):
        ds = moxi.Dataset(samples=["a", "b", "c"], subjects=["p", "q", "r"])
        ds.samples.fields = {"run": run(ds) if callable(run) else run}
        ds.set_keys({"batch": "run"})
        return ds

    out = round_trip(study(["r1", "r1", None]), tmp_path)
    assert out.get_keys() == {"batch": "run"} and list(out.table()["run"])[:2] == ["r1", "r1"]
    assert list(round_trip(study([1, 1, 100000]), tmp_path).samples.fields["run"]) == ["1", "1", "100000"]
    assert list(round_trip(study(np.array([1.0, 1.0, 2.0])), tmp_path).samples.fields["run"]) == ["1", "1", "2"]

    def table(ds):
        ds.add_axis("run", ["r1", "r2"], feature=False, fields={"machine": ["x", "y"]})
        return ds.ref(["r2", None, "r1"], "run")

    assert list(round_trip(study(table), tmp_path).table()["run"]) == ["r2", None, "r1"]
    for bad in ([True, False, True], [DAY] * 3, lambda ds: moxi.Ref([0, 1, 2], "nowhere")):
        with pytest.raises(moxi.UsageError, match="batches are text"):
            moxi.write(study(bad), tmp_path / "x.moxi")
    with pytest.raises(moxi.UsageError, match="whole numbers"):
        study([0.5, 1.0, 2.0])
    ds = study(["r1", "r1", "r2"])
    ds.add_axis("test", ["t"], feature=False, fields={"run": [0.5]}, keys={"batch": None})
    out = round_trip(ds, tmp_path)
    assert out.get_keys("test") == {} and list(out.axes["test"].fields["run"]) == [0.5]


def test_other_references(tmp_path):
    ds = moxi.Dataset(samples=["a", "b"])
    ds.add_axis("tag", ["t1", "t2"], feature=False)
    ds.samples.fields["tags"] = lists(ds.ref(["t2", "t1"], "tag"), None)
    out = round_trip(ds, tmp_path)
    assert [None if v is None else v.tolist() for v in out.table()["tags"]] == [["t2", "t1"], None]
    ds.samples.fields = {"tag": ["t2", None]}
    ds.samples.field_info = {"tag": moxi.FieldInfo(ref="tag")}  # identifiers, without a Ref
    assert round_trip(ds, tmp_path).samples.fields["tag"] == moxi.Ref([1, -1], "tag")
    ds.samples.fields = {"tag": ["t2", "t9"]}
    with pytest.raises(moxi.UsageError, match="'t9' is not on the axis 'tag'"):
        moxi.write(ds, tmp_path / "x.moxi")
    with pytest.raises(moxi.UsageError, match="'t9' is not on the axis 'tag'"):
        ds.ref(["t9"], "tag")


def test_refused(tmp_path):
    def refuse(match, change, make=study):
        ds = make()
        change(ds)
        with pytest.raises(moxi.UsageError, match=match):
            moxi.write(ds, tmp_path / "x.moxi")
        assert not (tmp_path / "x.moxi").exists()

    def attribute(key, value):
        return lambda ds: ds.samples.attributes.update({key: value})

    refuse("the key 'time' is 'date', and no axis", lambda ds: ds.samples.fields.pop("date"))
    refuse("has no field of that name", attribute("time_key", "when"))
    refuse("times are dates", lambda ds: ds.samples.fields.update(date=["now"] * 4))
    refuse("times are dates", lambda ds: ds.samples.fields.update(date=[True] * 4))
    refuse("subjects are text, an enum or references to an axis", lambda ds: ds.samples.fields.update(subject=moxi.Ref([0] * 4, "nowhere")))
    refuse("one string", lambda ds: ds.attributes.update(subject_key=["subject", "date"]))
    refuse("must be True or False", lambda ds: setattr(ds.axes["subject"], "feature", "yes"), lambda: moxi.Dataset(samples=["a"], subjects=["b"]))
    ds = study()
    for match, call in {
            "keys must be a dict": lambda: ds.set_keys({"time_end": "date"}),
            "name of one column": lambda: ds.set_keys({"subject": 1}),
            "no field 'y'": lambda: ds.set_keys({"subject": "y"}, "sample"),
            "no axis 'x'": lambda: ds.get_keys("x"),
            "must be True or False": lambda: ds.add_axis("x", ["a"], feature=1),
            "is that of the samples or of features": lambda: moxi.Dataset(
                {"subject": np.zeros((1, 1))}, samples=moxi.Axis(["a"], {"who": ["b"]}), features={"subject": ["f"]}, keys={"subject": "who"})}.items():
        with pytest.raises(moxi.UsageError, match=match):
            call()


@pytest.mark.skipif(not HAS_PANDAS, reason="needs pandas")
def test_data_frames(tmp_path):
    import pandas as pd

    samples = pd.DataFrame({"subject": ["anna", "ben"], "date": pd.to_datetime(["2026-01-05", "2026-01-06"])}, index=["s1", "s2"])
    meds = pd.DataFrame({"subject": [7, 8], "date": pd.to_datetime(["2026-01-01", None])}, index=["M1", "M2"])
    before = samples.copy(), meds.copy()
    ds = moxi.Dataset(samples=samples, keys=KEYS)
    ds.add_axis("medication", meds, feature=False)
    assert ds.axes["subject"].ids.tolist() == ["anna", "ben", "7", "8"]
    pd.testing.assert_frame_equal(samples, before[0])
    pd.testing.assert_frame_equal(meds, before[1])
    out = round_trip(ds, tmp_path, pandas=True)
    assert out.samples.field_info["subject"].ref == "subject" and list(out.samples.fields["subject"]) == [0, 1]
    assert list(out.table()["subject"]) == ["anna", "ben"]
    assert list(out.table("medication")["subject"]) == ["7", "8"] and list(out.table("medication").index) == ["M1", "M2"]
    assert list(out.table("medication").columns) == ["subject", "date"]
    again = round_trip(out, tmp_path)
    assert again.axes["medication"].fields["subject"] == moxi.Ref([2, 3], "subject")
