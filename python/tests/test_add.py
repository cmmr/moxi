"""Adding to a file with one call."""

import importlib.util
import inspect
import os

import numpy as np
import pytest

import moxi
from helper import ASVS, FIXED, SAMPLES, full_dataset, plain, round_trip


def test_same_as_a_dataset(tmp_path):
    """What the same calls make of a dataset is what is in the file."""
    path = tmp_path / "x.moxi"
    moxi.write(full_dataset(), path, file_written=FIXED)
    now = moxi.read(path, pandas=False)
    old = moxi.read(path, pandas=False)
    more = np.ma.masked_array([[1.5, 2], [0, 4]], mask=[[0, 0], [1, 0]])
    steps = [
        ("matrix", ["metabolites", more], dict(row_ids=[SAMPLES[2], SAMPLES[0]], col_ids=["m1", "m2"], attributes={"value_type": "intensity"})),
        ("axis", ["site", ["p", "q"]], dict(fields={"depth": [1, 2]}, feature=False)),
        ("axis", ["rain", ["r1", "r2"]], dict(fields={"at": moxi.Ref([1, 1], "site"), "day": np.array(["2026-01-01", "2026-01-02"], "M8[D]")},
                                      feature=False, keys={"subject": "at", "time": "day"})),
        ("tree", [[5] * 5 + [6]], dict(name="star", axis="asv")),
        ("hierarchy", [["Phylum"]], dict(name="short", axis="asv"))]
    for kind, args, options in steps:
        before = moxi.info(path).sha256
        sha256 = getattr(moxi, f"add_{kind}")(path, *args, **options)
        getattr(now, f"add_{kind}")(*args, **options)
        got = moxi.read(path, pandas=False)
        assert got.sha256 == sha256 and got.attributes["derived_from"].tolist() == [before]
        want = round_trip(now, tmp_path)
        for part in ("axes", "matrices", "trees", "hierarchies"):
            assert plain(getattr(got, part)) == plain(getattr(want, part)), (kind, part)
    assert got.history["action"].tolist()[2:] == ["add_matrix", "add_axis", "add_axis", "add_tree", "add_hierarchy"]
    assert got.history["parameters"].tolist()[2:] == [f'{{"name": "{n}"}}' for n in ("metabolites", "site", "rain", "star", "short")]
    assert got.history["tool"].tolist()[:2] == old.history["tool"].tolist()
    del old.attributes["file_written"], old.attributes["file_writer"]
    assert {k: plain(got.attributes[k]) for k in old.attributes} == plain(old.attributes)
    assert ASVS == got.axes["asv"].ids.tolist()


def test_step(tmp_path):
    """What the caller says about a step is in its row, and nowhere else."""
    path = tmp_path / "x.moxi"
    first = moxi.write(full_dataset(), path)
    n = len(moxi.read(path, pandas=False).history["action"])
    second = moxi.add_axis(path, "a", ["1"], feature=False)
    history = moxi.read(path, pandas=False).history
    assert not {"citations", "environment", "duration"} & set(history) and [list(x) for x in history["inputs"][n:]] == [[first]]
    moxi.add_axis(path, "b", ["1"], feature=False, step={
        "citations": ["10.1/a", "Persön (2025) T; U"], "inputs": (first, second, first), "environment": '{"python": "3"}', "duration": np.float32(0.5)})
    moxi.add_tree(path, [5] * 5 + [6], name="star", axis="asv", step={"citations": "10.1/b", "inputs": [], "duration": 0, "environment": None})
    sha256 = moxi.add_hierarchy(path, ["Phylum"], name="short", axis="asv", step={})
    h = {k: moxi.read(path, pandas=False).history[k] for k in ("citations", "inputs", "environment", "duration", "action")}
    assert h["action"].tolist()[n:] == ["add_axis", "add_axis", "add_tree", "add_hierarchy"]
    assert [x if x is None else list(x) for x in h["citations"].tolist()[n:]] == [None, ["10.1/a", "Persön (2025) T; U"], ["10.1/b"], None]
    inputs = [list(x) for x in h["inputs"].tolist()[n:]]
    assert inputs[:2] == [[first], [second, first]] and [len(x) for x in inputs] == [1, 2, 1, 1]  # the file itself is first, and there once
    assert inputs[3] == moxi.read(path).attributes["derived_from"].tolist()
    assert h["environment"].tolist()[n:] == [None, '{"python": "3"}', None, None]
    assert h["duration"].tolist()[n:] == [None, 0.5, 0, None]
    assert all(h[k].tolist()[:n + 1] == [None] * (n + 1) for k in ("citations", "environment", "duration"))
    for step, match in [({"tool": "x"}, "a dict with any of"), (["x"], "a dict with any of"), ({"citations": [1]}, "list of str"), ({"citations": [None]}, "list of str"),
                        ({"inputs": ["x.moxi"]}, "sha256 of a file"), ({"environment": {}}, "must be a str"), ({"duration": "1"}, "number of seconds"),
                        ({"duration": True}, "number of seconds"), ({"duration": float("nan")}, "number of seconds")]:
        with pytest.raises(moxi.UsageError, match=match):
            moxi.add_axis(path, "c", ["1"], feature=False, step=step)
    with pytest.raises(ValueError, match="null"):
        moxi.add_axis(path, "c", ["1"], feature=False, step={"citations": ["a\0b"]})
    assert moxi.info(path).sha256 == sha256
    with pytest.raises(TypeError):
        moxi.Dataset().add_axis("c", ["1"], step={})


def test_failures_change_nothing(tmp_path):
    path = tmp_path / "x.moxi"
    ds = moxi.Dataset(samples=moxi.Axis(["s"], {"who": ["a"]}), keys={"subject": "who"})
    sha256 = moxi.write(ds, path)
    for match, call in {
            "already": lambda: moxi.add_axis(path, "sample", ["x"]),
            "not on the axis": lambda: moxi.add_matrix(path, "m", np.ones((1, 1)), row_ids=["nobody"], col_ids=["f"]),
            "changes the axis 'subject'": lambda: moxi.add_axis(path, "e", ["1"], feature=False, fields={"who": ["b"]})}.items():
        with pytest.raises(moxi.UsageError, match=match):
            call()
    with pytest.raises(FileNotFoundError):
        moxi.add_axis(tmp_path / "y.moxi", "a", ["b"])
    assert moxi.info(path).sha256 == sha256 and [f for f in os.listdir(tmp_path) if not f.endswith(".lock")] == ["x.moxi"]
    moxi.add_axis(path, "e", ["1"], feature=False, fields={"who": ["a"]})
    out = moxi.read(path)
    assert list(out.table("e")["who"]) == ["a"] and out.history is not None
    assert "carried over" in inspect.getdoc(moxi.add_axis) and moxi.add_axis.__name__ == "add_axis"


def _text(path, keys):
    """A file whose samples have a subject as text. Only another program gives it the key
    without an axis of subjects, since this package makes one."""
    fields = {"who": np.array(["anna", None, "ben"], object), "site": moxi.Enum([1, 2, 1], ["oral", "gut", "skin"]), "n": [1, 2, 3]}
    ds = moxi.Dataset(samples=moxi.Axis(["s1", "s2", "s3"], fields, field_info={"who": moxi.FieldInfo(attributes={"note": "x"})}))
    if os.path.exists(path):
        os.remove(path)
    moxi.write(ds, path)
    if keys:
        writer, memory = moxi._core.open_writer(os.fspath(path), 9, True, 2 ** 22, True), moxi._core.open_dataset("x")
        memory.add_file(os.fspath(path), 0, "t", "1", "a", "{}", None, None, None, None)
        memory.add_attr(0, 0, "subject_key", memory.add_strings(["who"]), True)
        writer.add_dataset(memory, False)
        writer.finish(0, "test")
    return moxi.read(path, pandas=False)


def _last(path, column):
    return list(moxi.read(path, pandas=False).history[column])[-1]


def test_subjects_that_are_text(tmp_path):
    """A column that the file has as text becomes a reference when the subjects are added."""
    path = tmp_path / "x.moxi"
    people = dict(entries=["ben", "anna", "carla"], fields={"born": [1975, 1980, 1990]}, feature=False)
    before = _text(path, True)
    assert list(before.axes["sample"].fields["who"]) == ["anna", None, "ben"]
    moxi.add_axis(path, "other", ["1"], feature=False)  # which has nothing to do with the subjects
    assert list(moxi.read(path, pandas=False).axes["sample"].fields["who"]) == ["anna", None, "ben"]
    assert _last(path, "parameters") == '{"name": "other"}'
    moxi.add_axis(path, "subject", **people)
    a = moxi.read(path, pandas=False).axes["sample"]
    assert plain(a.fields["who"]) == plain(moxi.Ref([1, -1, 0], "subject")) and list(a.fields) == ["who", "site", "n"]
    assert a.field_info["who"].attributes == {"note": "x"}
    assert _last(path, "parameters") == '{"name": "subject", "linked": {"sample.who": "subject"}}'

    # without such a table, a new column makes the axis, and the older one is part of it
    _text(path, True)
    moxi.add_axis(path, "visit", ["v1", "v2"], fields={"who": ["dora", "anna"]}, feature=False)
    got = moxi.read(path, pandas=False)
    assert list(got.axes["subject"].ids) == ["anna", "ben", "dora"]
    assert list(got.table("sample")["who"]) == ["anna", None, "ben"] and list(got.table("visit")["who"]) == ["dora", "anna"]

    # a subject who is not in the table
    sha256 = _text(path, True).sha256
    with pytest.raises(moxi.UsageError, match="'anna' is not on the axis 'subject'"):
        moxi.add_axis(path, "subject", ["ben"], fields={"born": [1975]}, feature=False)
    assert moxi.info(path).sha256 == sha256


def test_add_ref(tmp_path):
    path = tmp_path / "x.moxi"
    now = _text(path, False)
    for name, ids, field in (("person", ["ben", "anna", "carla"], "who"), ("place", ["skin", "gut"], "site")):
        moxi.add_axis(path, name, ids, fields={"k": list(range(len(ids)))}, feature=False)
        now.add_axis(name, ids, fields={"k": list(range(len(ids)))}, feature=False)
        sha256 = moxi.add_ref(path, field, name, step={"duration": 1})
        now.add_ref(field, name)
        got = moxi.read(path, pandas=False)
        assert got.sha256 == sha256 and plain(got.axes) == plain(round_trip(now, tmp_path).axes)
        assert _last(path, "action") == "add_ref" and _last(path, "parameters") == f'{{"linked": {{"sample.{field}": "{name}"}}}}'
    assert list(now.table("sample")["site"]) == ["gut", "skin", "gut"]
    for match, args in {"refers to the axis 'person' already": ("who", "person"), "'sample.n' is neither text nor an enum": ("n", "person"),
                        "axis 'sample' has no field 'x'": ("x", "person"), "there is no axis 'nowhere'": ("who", "nowhere")}.items():
        for call in (now.add_ref, lambda *a: moxi.add_ref(path, *a)):
            with pytest.raises(moxi.UsageError, match=match):
                call(*args)
    assert moxi.info(path).sha256 == sha256
    _text(path, False)
    sha256 = moxi.add_axis(path, "person", ["ben"], feature=False)
    with pytest.raises(moxi.UsageError, match="'anna', a value of the field 'sample.who', is not on the axis 'person'"):
        moxi.add_ref(path, "who", "person")
    assert moxi.info(path).sha256 == sha256
    if importlib.util.find_spec("pandas"):
        ds = moxi.read(path)
        ds.axes["person"] = moxi.Axis(["ben", "anna"])
        ds.add_ref("who", "person", axis="sample")
        ds.add_axis("place", ["skin", "gut"], feature=False)
        ds.add_ref("site", "place")
        assert list(round_trip(ds, tmp_path).table("sample")["site"]) == ["gut", "skin", "gut"]


def test_set_default(tmp_path):
    path = tmp_path / "x.moxi"
    ds = moxi.Dataset({"one": np.array([[1, 2]]), "two": np.array([[3, 4]])}, samples=moxi.Axis(["s"], {"who": ["p"]}), subjects=["p"],
                      features={"one": ["a", "b"], "two": ["c", "d"]}, keys={"subject": "who"})
    moxi.write(ds, path)
    for name in ("one", "two", "two"):
        sha256 = moxi.set_default(path, name, step={"duration": 0})
        ds.set_default(name)
        got = moxi.read(path, pandas=False)
        assert got.sha256 == sha256 and got.attributes["default"] == ds.attributes["default"] == name
        assert got.matrix().values.tolist() == ds.matrix().values.tolist() == ds.matrices[name].values.tolist()
        assert got.attributes["subject_key"] == "who" and _last(path, "parameters") == f'{{"default": "{name}"}}'
    moxi.add_matrix(path, "three", np.array([[5]]), col_ids=["e"])  # which leaves it as it is
    got = moxi.read(path, pandas=False)
    assert got.attributes["default"] == "two" and _last(path, "parameters") == '{"name": "three"}'
    for call in (ds.set_default, lambda name: moxi.set_default(path, name)):
        with pytest.raises(moxi.UsageError, match="there is no matrix 'four'; there is 'one', 'two'"):
            call("four")
    assert moxi.info(path).sha256 == got.sha256
