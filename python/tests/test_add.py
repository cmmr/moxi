"""Adding to a file with one call."""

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
