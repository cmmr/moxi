"""Subjects, events and the structural keys (sections 8.1, 15.1 and 15.7 of the specification)."""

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


def with_events():
    ds = study(subjects=moxi.Axis(["ben", "anna", "carl"], {"sex": ["m", "f", None]}))
    ds.add_axis("drug", ["D1", "D2"], fields={"class": ["antibiotic", None]}, role="other")
    ds.add_axis("medication", None, role="event", keys={"time_end": "end"}, fields={
        "subject": ["anna", "ben", "anna"], "drug": ds.ref(["D2", "D1", None], "drug"),
        "date": DAY - np.arange(1, 4).astype("m8[D]"), "end": np.array([DAY, "NaT", DAY], "M8[D]"), "dose": [0.5, 250, 1]})
    return ds


def test_round_trip(tmp_path):
    ds = with_events()
    assert {n: a.role for n, a in ds.axes.items()} == {"sample": "sample", "subject": "subject", "drug": "other", "medication": "event"}
    assert ds.axes["medication"].ids.tolist() == ["medication:1", "medication:2", "medication:3"]
    assert ds.get_keys() == KEYS and ds.get_keys("drug") == {}
    assert ds.get_keys("medication") == {"subject": "subject", "time": "date", "time_end": "end"}
    assert "keys: subject = subject, time = date" in repr(ds) and "more attribute" not in repr(ds)
    out = round_trip(ds, tmp_path)
    assert out.version == "0.3" and {n: a.role for n, a in out.axes.items()} == {n: a.role for n, a in ds.axes.items()}
    assert out.attributes["subject_key"] == "subject" and out.axes["medication"].attributes == {"time_end_key": "end"}
    assert out.samples.fields["subject"] == moxi.Ref([1, 1, 0, -1], "subject")
    assert out.axes["medication"].fields["drug"] == moxi.Ref([1, 0, -1], "drug")
    for x in (ds, out):
        assert list(x.table()["subject"]) == ["anna", "anna", "ben", None]
        assert list(x.table("medication")["drug"]) == ["D2", "D1", None]
        assert list(x.table("subject")["sex"]) == ["m", "f", None]
    assert round_trip(out, tmp_path).samples.fields["subject"] == out.samples.fields["subject"]
    assert [a.role for a in moxi.info(tmp_path / "round_trip.moxi").axes] == ["sample", "subject", "other", "event"]


def test_subjects_are_made(tmp_path):
    ds = study()
    assert list(ds.axes) == ["sample", "subject"] and ds.axes["subject"].ids.tolist() == ["anna", "ben"]
    ds.add_axis("symptom", None, role="event", fields={"subject": moxi.Enum.from_strings(["carl", "ben"]), "date": np.array([DAY, DAY])})
    assert ds.axes["subject"].ids.tolist() == ["anna", "ben", "carl"]  # as long as it has nothing else
    assert list(round_trip(ds, tmp_path).table("symptom")["subject"]) == ["carl", "ben"]
    ds.axes["subject"].fields["age"] = [1, 2, 3]
    with pytest.raises(moxi.UsageError, match="'dora' is not on the axis 'subject'"):
        ds.add_axis("more", None, role="event", fields={"subject": ["dora"], "date": [DAY]})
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
    ds.add_axis("site", ["pond"], role="subject")
    ds.add_axis("rain", None, role="event", fields={"subject": ds.ref(["pond"], "site"), "date": [DAY]})
    assert list(round_trip(ds, tmp_path).table("rain")["subject"]) == ["pond"]
    with pytest.raises(moxi.UsageError, match="several axes of subjects"):
        ds.add_axis("snow", None, role="event", fields={"subject": ["pond"], "date": [DAY]})
    ds.add_axis("snow", None, role="event", fields={"subject": ["pond"], "date": [DAY]}, field_info={"subject": moxi.FieldInfo(ref="site")})
    assert list(round_trip(ds, tmp_path).table("snow")["subject"]) == ["pond"]


def test_events_of_samples(tmp_path):
    ds = moxi.Dataset(samples=["a", "b"], keys={"sample": "of"})
    ds.add_axis("biopsy", None, role="event", fields={"of": ["b", "b"], "stage": [1, 2]})
    ds.add_axis("scan", ["x"], role="event", fields={"sample": ["a"], "of": ["above"]}, keys={"sample": "sample"})
    out = round_trip(ds, tmp_path)
    assert out.axes["biopsy"].fields["of"] == moxi.Ref([1, 1], "sample")
    assert list(out.table("scan")["of"]) == ["above"] and out.get_keys("scan") == {"sample": "sample"}


def test_one_type_for_start_and_end(tmp_path):
    def times(start, end):
        ds = moxi.Dataset(samples=["s"], subjects=["p"], keys={"subject": "p", "time": "from", "time_end": "to"})
        ds.add_axis("e", None, role="event", fields={"p": ["p"] * len(start), "from": start, "to": end})
        fields = round_trip(ds, tmp_path).axes["e"].fields
        return fields["from"], fields["to"]

    def same(got, want):
        assert got.dtype == want.dtype and np.array_equal(got, want)
    start, end = times([1, 200], [3, 300])
    same(start, np.array([1, 200]))
    same(end, np.array([3, 300]))
    same(times([0, 200], [-3, 300])[0], np.array([0, 200]))
    same(times([1, 200], [3.5, 300])[0], np.array([1.0, 200.0]))
    same(times(np.array([1, 2], np.float32), np.array([0.1, 2]))[1], np.array([0.1, 2]))
    assert np.ma.getmaskarray(times([1, 200], [None, None])[1]).all()
    assert np.isnat(times([DAY, DAY], [None, None])[1]).all()
    same(times([DAY, DAY], [DAY, DAY])[1], np.array([DAY, DAY]))
    levels = ["a", "b"]
    assert times(moxi.Enum([0, 1], levels, True), moxi.Enum(np.array([1, 1], np.uint16), levels, True))[1] == moxi.Enum([1, 1], levels, True)
    with pytest.raises(moxi.UsageError, match="not of the same type"):
        times([DAY], [FIXED])


def test_other_references(tmp_path):
    ds = moxi.Dataset(samples=["a", "b"])
    ds.add_axis("tag", ["t1", "t2"], role="other")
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
    refuse("role 'subject'", lambda ds: ds.samples.fields.update(subject=moxi.Ref([0] * 4, "sample")))
    refuse("reference to the samples", attribute("sample_key", "subject"))
    refuse("no field for 'time'", lambda ds: ds.samples.attributes.update(time_end_key="x"),
           lambda: moxi.Dataset(samples=moxi.Axis(["a"], {"x": [1]})))
    refuse("one string", lambda ds: ds.attributes.update(subject_key=["subject", "date"]))
    refuse("must belong to a subject or a sample", lambda ds: ds.add_axis("e", None, fields={"x": [1]}, role="event"))
    ds = study()
    for match, call in {
            "keys must be a dict": lambda: ds.set_keys({"who": "subject"}),
            "name of one column": lambda: ds.set_keys({"subject": 1}),
            "no field 'y'": lambda: ds.set_keys({"subject": "y"}, "sample"),
            "no axis 'x'": lambda: ds.get_keys("x"),
            "role must be": lambda: ds.add_axis("x", ["a"], role="patient"),
            "name 'subject' is taken": lambda: moxi.Dataset(
                {"subject": np.zeros((1, 1))}, samples=moxi.Axis(["a"], {"who": ["b"]}), features={"subject": ["f"]}, keys={"subject": "who"})}.items():
        with pytest.raises(moxi.UsageError, match=match):
            call()


@pytest.mark.skipif(not HAS_PANDAS, reason="needs pandas")
def test_data_frames(tmp_path):
    import pandas as pd

    samples = pd.DataFrame({"subject": ["anna", "ben"], "date": pd.to_datetime(["2026-01-05", "2026-01-06"])}, index=["s1", "s2"])
    events = pd.DataFrame({"subject": [7, 8], "date": pd.to_datetime(["2026-01-01", "2025-06-01"]), "end": pd.to_datetime(["2026-01-10", None])})
    before = samples.copy(), events.copy()
    ds = moxi.Dataset(samples=samples, keys=KEYS)
    ds.add_axis("medication", events, role="event", keys={"time_end": "end"})
    assert ds.axes["subject"].ids.tolist() == ["anna", "ben", "7", "8"]
    pd.testing.assert_frame_equal(samples, before[0])
    pd.testing.assert_frame_equal(events, before[1])
    out = round_trip(ds, tmp_path, pandas=True)
    assert out.samples.field_info["subject"].ref == "subject" and list(out.samples.fields["subject"]) == [0, 1]
    assert list(out.table()["subject"]) == ["anna", "ben"]
    assert list(out.table("medication")["subject"]) == ["7", "8"] and list(out.table("medication").index) == ["medication:1", "medication:2"]
    assert list(out.table("medication").columns) == ["subject", "date", "end"]
    again = round_trip(out, tmp_path)
    assert again.axes["medication"].fields["subject"] == moxi.Ref([2, 3], "subject")
    # dates of a file, and those that pandas made
    days = moxi.Dataset(samples=["s"], subjects=["p"], keys={"subject": "p", "time": "a", "time_end": "b"})
    days.add_axis("e", pd.DataFrame({"p": ["p"], "a": pd.to_datetime(["2026-01-05"]), "b": pd.to_datetime(["2026-01-06"])}), role="event",
                  field_info={"a": moxi.FieldInfo(type="date")})
    assert round_trip(days, tmp_path).axes["e"].fields["b"].dtype == np.dtype("M8[D]")
