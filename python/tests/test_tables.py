"""Subjects and other tables (sections D8.1 and U7.2 of the specification)."""

import numpy as np
import pytest

import moxi
from helper import HAS_PANDAS, lists, round_trip

DAY = np.datetime64("2026-01-05", "D")


def study():
    """Three samples of two subjects, and one that is of nobody."""
    ds = moxi.Dataset(samples=moxi.Axis(["s1", "s2", "s3", "s4"], {
        "subject": ["anna", "anna", "ben", None], "date": DAY + np.array([0, 30, 1, 2], "m8[D]")}))
    ds.add_axis("subjects", moxi.Axis(["ben", "anna", "carl"], {"sex": ["m", "f", None]}), feature=False)
    ds.add_ref("subject", "subjects")
    return ds


def test_related_tables(tmp_path):
    ds = study()
    ds.add_axis("drugs", ["D1", "D2"], feature=False, fields={"class": ["antibiotic", None]})
    ds.add_axis("medications", ["M1", "M2", "M3"], feature=False, fields={
        "subject": ds.ref(["anna", "ben", "anna"], "subjects"), "drug": ds.ref(["D2", "D1", None], "drugs"),
        "dose": [0.5, 250, 1]})
    features = {"samples": False, "subjects": False, "drugs": False, "medications": False}
    assert {n: a.feature for n, a in ds.axes.items()} == features
    out = round_trip(ds, tmp_path)
    assert {n: a.feature for n, a in out.axes.items()} == features
    assert out.samples.fields["subject"] == moxi.Ref([1, 1, 0, -1], "subjects")
    for x in (ds, out):
        assert list(x.table()["subject"]) == ["anna", "anna", "ben", None]
        assert list(x.table("medications")["drug"]) == ["D2", "D1", None]
        assert list(x.table("subjects")["sex"]) == ["m", "f", None]
    assert round_trip(out, tmp_path).samples.fields["subject"] == out.samples.fields["subject"]


def test_names_that_are_not_registered(tmp_path):
    """The attributes `subject_key` and the like mean nothing to the format."""
    ds = moxi.Dataset(samples=moxi.Axis(["a"], {"subject": ["x"]}), attributes={"subject_key": "nothing", "time_key": [1, 2]})
    ds.samples.attributes["batch_key"] = 0.5
    out = round_trip(ds, tmp_path)
    assert out.attributes["subject_key"] == "nothing" and list(out.attributes["time_key"]) == [1, 2]
    assert out.samples.attributes == {"batch_key": 0.5} and list(out.samples.fields["subject"]) == ["x"]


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
    def refuse(match, change):
        ds = study()
        change(ds)
        with pytest.raises(moxi.UsageError, match=match):
            moxi.write(ds, tmp_path / "x.moxi")
        assert not (tmp_path / "x.moxi").exists()

    refuse("an axis 'nowhere' that does not exist", lambda ds: ds.samples.fields.update(subject=moxi.Ref([0] * 4, "nowhere")))
    refuse("must be True or False", lambda ds: setattr(ds.axes["subjects"], "feature", "yes"))
    with pytest.raises(moxi.UsageError, match="must be True or False"):
        study().add_axis("x", ["a"], feature=1)
    with pytest.raises(moxi.UsageError, match="'dora', a value of the field 'samples.who', is not on the axis 'subjects'"):
        ds = study()
        ds.samples.fields["who"] = ["dora", "anna", "ben", None]
        ds.add_ref("who", "subjects")


@pytest.mark.skipif(not HAS_PANDAS, reason="needs pandas")
def test_data_frames(tmp_path):
    import pandas as pd

    samples = pd.DataFrame({"subject": ["anna", "ben"], "date": pd.to_datetime(["2026-01-05", "2026-01-06"])}, index=["s1", "s2"])
    subjects = pd.DataFrame({"born": [1980, 1975]}, index=["anna", "ben"])
    before = samples.copy(), subjects.copy()
    ds = moxi.Dataset(samples=samples)
    ds.add_axis("subjects", subjects, feature=False)
    ds.add_ref("subject", "subjects")
    pd.testing.assert_frame_equal(samples, before[0])
    pd.testing.assert_frame_equal(subjects, before[1])
    out = round_trip(ds, tmp_path, pandas=True)
    assert out.samples.field_info["subject"].ref == "subjects" and list(out.samples.fields["subject"]) == [0, 1]
    assert list(out.table()["subject"]) == ["anna", "ben"]
    assert round_trip(out, tmp_path).samples.fields["subject"] == moxi.Ref([0, 1], "subjects")
