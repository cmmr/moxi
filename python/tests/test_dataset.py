"""Building datasets, getting things out of them, and their summaries."""

import numpy as np
import pytest

import moxi
from helper import FIXED, HMP50, full_dataset, lists, plain, round_trip


def test_readme_example(tmp_path):
    counts = np.array([[5, 0, 3], [0, 9, 1]])
    ds = moxi.Dataset(
        {"16s": counts}, samples=moxi.Axis(["s1", "s2"], {"age": [31, None]}),
        features=moxi.Axis(["asv1", "asv2", "asv3"], {"Phylum": ["Bacillota", "Bacillota", None], "Genus": ["Blautia", None, None]}),
        taxonomy=["Phylum", "Genus"], attributes={"title": "An example", "data_license": "CC-BY-4.0"})
    ds.samples.field_info["age"] = moxi.FieldInfo(attributes={"unit": "years"})
    x = round_trip(ds, tmp_path)
    assert list(x.axes) == ["samples", "16s_cols"] and x.hierarchies[0].name == "hierarchy1"
    assert x.matrix().values.tolist() == counts.tolist()
    assert x.samples.field_info["age"].attributes == {"unit": "years"}
    assert x.hierarchy()["Genus"].tolist() == ["Blautia", None, None]


def test_history_columns(tmp_path):
    """Those that the format defines have their types, also when no value is known."""
    ds = moxi.Dataset(samples=["a"])
    when, a_hash = FIXED + np.arange(2), "0a" * 32
    ds.history = {
        "time": when, "tool": ["x", None], "version": [None, None], "citations": [["10.1/a", "Person (2025) T; U"], None],
        "inputs": [[], [a_hash]], "environment": ["{}", None], "duration": [2, None], "tools": [1, 2]}
    x = round_trip(ds, tmp_path)
    assert list(x.history) == list(ds.history)
    assert x.history["time"].tolist() == when.tolist() and x.history["version"].tolist() == [None, None]
    assert [None if v is None else v.tolist() for v in x.history["citations"]] == ds.history["citations"]
    assert [v.tolist() for v in x.history["inputs"]] == ds.history["inputs"]
    assert x.history["duration"].dtype.kind == "i" and x.history["tools"].tolist() == [1, 2]
    for n in (0, 2):  # nothing is known, or there are no steps
        ds.history = {k: [None] * n for k in ("time", "tool", "citations", "inputs", "environment", "duration")}
        x = round_trip(ds, tmp_path)
        assert [len(v) for v in x.history.values()] == [n] * 6
        assert round_trip(x, tmp_path).sha256 == x.sha256


def test_number_attributes_keep_their_kind(tmp_path):
    ds = moxi.Dataset(np.ones((1, 2)), samples=["a"], features=["x", "y"])
    for value in (1000, 0.5):
        ds.matrices["matrix"].attributes["depth"] = value
        got = round_trip(ds, tmp_path).matrices["matrix"].attributes["depth"]
        assert got == value and type(got) is type(value)


def test_new_axis_from_a_matrix():
    ds = moxi.Dataset(samples=["a", "b"])
    m = ds.add_matrix("m", np.eye(2), col_ids=["x", "y"])
    assert ds.axes["m_cols"].ids.tolist() == ["x", "y"] and ds.axes["m_cols"].feature is True
    assert not m.symmetric
    s = ds.add_matrix("d", np.eye(2), "samples")
    assert s.symmetric
    assert not ds.add_matrix("e", np.eye(2), "samples", symmetric=False).symmetric
    assert not ds.add_matrix("f", np.eye(2), "samples", col_ids=["b", "a"]).symmetric


def test_default_matrix(tmp_path):
    path = tmp_path / "x.moxi"
    ds = moxi.Dataset(samples=["a"])
    with pytest.raises(moxi.MoxiError, match="no matrices"):
        ds.matrix()
    ds.add_matrix("m", [[1]], "samples")
    assert ds.matrix() is ds.matrices["m"]
    ds.add_matrix("n", [[2]], "samples")
    moxi.write(ds, path)
    assert "default" not in moxi.read(path).attributes and moxi.info(path).default == "m"  # the first
    assert ", default" not in repr(ds) and ", default" not in repr(moxi.info(path))
    for f in (ds.matrix, lambda *a: moxi.read_matrix(path, *a)):
        assert f().values.tolist() == [[1]]
        with pytest.raises(moxi.MoxiError, match="no matrix 'q'"):
            f("q")
        assert f("n").values.tolist() == [[2]]
    ds.attributes["default"] = "n"
    moxi.write(ds, path)
    assert ds.matrix() is ds.matrices["n"]
    assert moxi.read_matrix(path).values.tolist() == [[2]]
    assert moxi.info(path).default == "n" and repr(moxi.info(path)).count(", default") == 1


def test_the_name_of_the_samples(tmp_path):
    """The first axis is called ``samples``, and some other spellings mean it."""
    path = tmp_path / "x.moxi"
    ds = moxi.Dataset(samples=moxi.Axis(["s1", "s2"], {"age": [1, 2]}))
    assert list(ds.axes) == ["samples"]
    for name in ("sample", "samples", "Samples", "SAMPLE"):
        assert list(ds.table(name)["age"]) == [1, 2]
        with pytest.raises(moxi.UsageError, match="already is an axis named 'samples'"):
            ds.add_axis(name, ["a"])
    with pytest.raises(moxi.UsageError, match="its name is 'samples' and not 'people'"):
        ds.axes, axes = {}, ds.axes
        ds.add_axis("people", ["a"], feature=False)
    ds.axes = axes
    ds.add_axis("runs", ["r1", "r2"], feature=False, fields={"sample": ["s2", "s2"], "twin": moxi.Ref([0, -1], "Sample")})
    ds.add_ref("sample", "SAMPLE", axis="runs")
    ds.add_matrix("d", [[0, 1], [1, 0]], "sample", row_axis="Samples")
    ds.matrices["d"].row_axis = "Sample"
    out = round_trip(ds, tmp_path)
    assert (out.matrices["d"].row_axis, out.matrices["d"].col_axis) == ("samples", "samples")
    assert list(out.table("runs")["sample"]) == ["s2", "s2"] and list(out.table("runs")["twin"]) == ["s1", None]
    for names in (["sample", "runs"], ["samples", "Sample"], ["runs", "samples"]):
        ds.axes = dict(zip(names, ds.axes.values()))
        with pytest.raises(moxi.UsageError, match="is called 'samples'"):
            moxi.write(ds, path)


def test_read_matrix_is_that_of_read(tmp_path):
    path = tmp_path / "x.moxi"
    moxi.write(full_dataset(), path)
    x = moxi.read(path, pandas=False)
    for name, m in x.matrices.items():
        assert plain(moxi.read_matrix(path, name, pandas=False)) == plain(m)


def test_derive(tmp_path):
    ds = full_dataset()
    ds.attributes["file_author"] = ["me"]
    x = round_trip(ds, tmp_path)
    old = x.sha256
    other = round_trip(moxi.Dataset(samples=["a"]), tmp_path)
    x.derive()
    assert x.sha256 is None
    assert x.attributes["derived_from"].tolist() == [old]
    assert not {"file_written", "file_writer", "file_author"} & set(x.attributes)
    assert x.attributes["identifier"] == "id \u00e9"
    y = round_trip(x, tmp_path)
    y.derive([y, other, old, y])
    assert len(y.attributes["derived_from"]) == 3
    with pytest.raises(moxi.MoxiError, match="64"):
        y.derive("abc")


def test_newick():
    ds = moxi.Dataset(samples=["a b", "c'd", "e_f", "g"])
    ds.add_tree([5, 4, 4, 7, 5, 6, 7], axis="samples", label=["", "x:y", None], length=[1, 1e-7, 0.1, 0, 2, 3, np.nan])
    assert ds.newick() == "(('a b':1,('c''d':1e-07,'e_f':0.1):2)'x:y':3);"
    ds.add_tree([4] * 4 + [5], name="star", axis="samples", length=[0.1, 0.2, 0.3, 0.4, 0], support=[0.5])
    assert ds.newick("star") == "[&R] ('a b':0.1,'c''d':0.2,'e_f':0.3,g:0.4)0.5:0;"
    ds.tree("star").rooted = False
    assert ds.newick("star").startswith("('a b'")
    ds.tree("star").label = ["root"]
    assert ds.newick("star").endswith(")'0.5:root':0;")
    ds.tree("star").support = None
    ds.tree("star").label = ["95"]
    assert ds.newick("star").endswith(")'95':0;")
    ds.add_tree([4] * 4, name="none", axis="samples")
    with pytest.raises(moxi.MoxiError, match="no entry"):
        ds.newick("none")
    with pytest.raises(moxi.MoxiError, match="more than one tree"):
        ds.newick()


def test_read_newick(tmp_path):
    ds = moxi.Dataset(samples=["a b", "c'd", "e_f", "g"])
    text = "((a_b:1,('c''d':1e-07,g:.5):2)'95:x':3,e_f)0.5;"
    with pytest.raises(moxi.UsageError, match="'a_b'; the axis has names with blanks where the tree has underscores; `underscores_as_blanks=True` lets these stand for them"):
        ds.add_tree(newick=text, axis="samples")
    with pytest.raises(moxi.UsageError, match="no tip of the tree"):
        ds.add_tree(newick="(x,y);", axis="samples")
    with pytest.raises(moxi.UsageError, match="1 of the 2 tips are not on the axis, the first is 'x'; `prune=True`"):
        ds.add_tree(newick="(x,g);", axis="samples")
    t = ds.add_tree(newick=text, axis="samples", underscores_as_blanks=True)
    assert t is ds.tree("tree1") and t.rooted and t.parent.tolist() == [5, 4, 6, 4, 5, 6, -1]
    assert t.label.tolist() == [None, "x", None] and t.support.tolist() == [None, 95, None]
    assert t.length.tolist() == [1, 1e-7, None, 0.5, 2, 3, None]
    assert ds.newick() == "(e_f,('a b':1,('c''d':1e-07,g:0.5):2)'95:x':3);".replace("e_f", "'e_f'")

    # from a file, which gives the name; with tips that are not on the axis
    path = tmp_path / "clusters.nwk"
    path.write_text("\ufeff[&U] (('a b',zz)70,e_f,(g,'e f')57387);\n", encoding="utf-8")
    with pytest.warns(UserWarning, match="57387 is not from 0 to 100"):
        t = ds.add_tree(newick=path, axis="samples", prune=True)
    assert t.name == "clusters" and not t.rooted and t.label.tolist() == ["70", "57387", None] and t.length is t.support is None
    t = ds.add_tree(newick=str(path), name="two", axis="samples", prune=True, node_labels="support", rooted=True)
    assert t.rooted and t.support.tolist() == [70, 57387, None] and t.label is None
    with open(path, "rb") as f:
        assert ds.add_tree(newick=f.read().decode("utf-8-sig"), axis="samples", prune=True, node_labels="name").name == "tree2"
    with pytest.raises(moxi.UsageError, match="already is a tree named 'clusters'"):
        ds.add_tree(newick=path, axis="samples", prune=True, node_labels="name")
    with pytest.raises(FileNotFoundError):
        ds.add_tree(newick="none.nwk", axis="samples")
    with pytest.raises(moxi.MoxiError, match=r"line 1: a '\(' is never closed"):
        ds.add_tree(newick="((a,b);", axis="samples")
    for wrong in {}, {"parent": [4], "newick": "(a);"}, {"newick": "(a);", "length": [1]}, {"parent": [4] * 4 + [-1], "prune": True}, \
            {"newick": "(a);", "node_labels": "x"}, {"newick": 5}:
        with pytest.raises(moxi.UsageError):
            ds.add_tree(axis="samples", **wrong)

    # without an axis
    t, tips = moxi.read_newick("(b,('a 1',c)x:2);")
    assert tips == ["b", "a 1", "c"] and t.parent.tolist() == [4, 3, 3, 4, -1] and t.label.tolist() == ["x", None]
    t, tips = moxi.read_newick("(b,('a 1',c)x:2);", ["c", "b", "q", "a_1"], prune=True)
    assert tips == ["c", "b", "q", "a_1"] and t.parent.tolist() == [4, 5, -1, -1, 5, -1]

    # adding to a file
    path = tmp_path / "x.moxi"
    moxi.write(ds, path)
    moxi.add_tree(path, newick="(g,'a b');", axis="samples", name="late")
    assert moxi.read(path).newick("late") == "('a b',g);" and len(moxi.read(path).trees) == 5


def test_newick_deep():
    """A tree that is one long ladder does not need a deep stack."""
    n = 20000
    parent = np.r_[n, np.arange(n, 2 * n - 1), np.arange(n + 1, 2 * n)]
    ds = moxi.Dataset(samples=[f"t{i}" for i in range(n)])
    ds.add_tree(parent, axis="samples")
    text = ds.newick()
    assert ds.add_tree(newick=text, axis="samples").parent.tolist() == ds.trees[0].parent.tolist()
    assert text.count("(") == n - 1 and text.startswith(f"(t{n - 1},(") and text.endswith(")));")


def test_enum_and_ref():
    e = moxi.Enum.from_strings(["b", None, "a", "b"])
    assert e.levels == ["a", "b"] and e.codes.tolist() == [1, None, 0, 1]
    assert (e[0], e[1], len(e)) == ("b", None, 4)
    assert list(e) == ["b", None, "a", "b"] == np.asarray(e).tolist()
    assert e[1:3] == moxi.Enum([-1, 0], ["a", "b"])
    assert e != moxi.Enum([1, -1, 0, 1], ["a", "b"], ordered=True)
    assert e != 5
    assert "levels: 'a', 'b'" in repr(e)
    assert moxi.Enum([0] * 3, [str(i) for i in range(300)]).codes.dtype == np.uint16
    r = moxi.Ref([3, -1], "asv")
    assert (r[0], r[1], list(r)) == (3, None, [3, None])
    assert r.index.dtype == moxi.Ref(np.array([3], np.uint64), "asv").index.dtype == np.uint32
    with pytest.raises(moxi.MoxiError, match="beyond"):
        moxi.Ref([2 ** 32 - 1], "asv")
    assert r == moxi.Ref(np.ma.masked_array([3, 9], mask=[False, True]), "asv") and r != moxi.Ref([3, -1], "x")


def test_info(tmp_path):
    path = tmp_path / "x.moxi"
    sha256 = moxi.write(full_dataset(), path, file_written=FIXED, file_writer="tests 1.0")
    info = moxi.info(path)
    assert info.sha256 == sha256 and info.version == "0.3" and info.file_size == path.stat().st_size
    assert info.axes[1] == ("asv", True, 5, 4)
    m = {m.name: m for m in info.matrices}
    assert m["counts"][1:7] == ("samples", "asv", 4, 5, "uint32", "sparse")
    assert m["distance"].symmetric and m["distance"].n_stored == 21
    assert info.trees[0] == ("tree1", "asv", True, 3)
    assert info.hierarchies[0].levels == ["Kingdom", "Phylum"]
    assert info.history == ["time", "tool", "version", "action", "parameters"]
    text = repr(info)
    for part in ("<moxi> x.moxi\n", "\u2500 @title Everything\n", "\u2500 asv <n = 5, 4 fields>\n",
                 "\u2500 counts <uint32: 4 samples \u00d7 5 asv, default>\n", "\u2500 clusters <tree: unrooted>\n",
                 "\u2500 hierarchy1 <hierarchy: Kingdom, Phylum>\n", "\nhistory <table: 2 steps>"):
        assert part in text
    assert text.endswith(">") and info.n_steps == 2
    assert "file_written" not in text and info.attributes["file_writer"] == "tests 1.0"
    assert "@title Everything" in repr(moxi.read(path)) and "counts <int64: 4 samples \u00d7 5 asv" in repr(moxi.read(path))
    assert repr(full_dataset())
    x = moxi.read(path, sparse=True)
    for part in [x.samples, *x.matrices.values(), *x.trees, *x.hierarchies]:
        assert repr(part).startswith("<")


@pytest.mark.skipif(not HMP50.exists(), reason="no sample file")
def test_info_of_the_sample_file():
    text = repr(moxi.info(HMP50)).split("\n")
    assert text[text.index("axes"):] == [
        "axes", "\u251c\u2500\u2500 samples <n = 50, 4 fields>", "\u2514\u2500\u2500 16s_features <n = 490, 7 fields>",
        "    \u251c\u2500\u2500 16s_phylogeny <tree: rooted>", "    \u2514\u2500\u2500 16s_taxonomy <hierarchy: Kingdom, Phylum, Class, Order, Family, Genus>", "",
        "matrices", "\u2514\u2500\u2500 16s <uint16: 50 samples \u00d7 490 16s_features>"]


def test_info_without_boxes(monkeypatch):
    """Where the output takes no such characters, as in many files on Windows, the lines are ASCII."""
    class Output:
        encoding = "cp1252"

    monkeypatch.setattr("sys.stdout", Output())
    text = repr(full_dataset())
    monkeypatch.undo()
    assert text.replace("\u00e9", "").isascii() and "`-- clusters <tree: unrooted>" in text and " samples x 5 asv" in text


def test_names_are_one_set(tmp_path):
    ds = moxi.Dataset({"16s": np.ones((2, 2))}, samples=["a", "b"], features=moxi.Axis(["x", "y"], {"rank": ["p", "q"]}))
    ds.add_tree([2, 2, 3], axis="samples")
    ds.add_tree([2, 2, 3], axis="samples")
    ds.add_axis("hierarchy1", ["k"])
    ds.add_hierarchy(["rank"])
    assert [t.name for t in ds.trees] == ["tree1", "tree2"] and ds.hierarchies[0].name == "hierarchy2"
    for name in ("16s", "16S", "16s_cols", "Tree1", "HIERARCHY2", "16s_attached_rows", "16S_Attached_Cols"):
        for add in (lambda: ds.add_axis(name, ["z"]), lambda: ds.add_matrix(name, [[1], [2]], col_ids=["z"]),
                    lambda: ds.add_tree([2, 2, 3], axis="samples", name=name), lambda: ds.add_hierarchy(["rank"], name=name)):
            with pytest.raises(moxi.UsageError, match="there already is|stand for the fields of one side"):
                add()
    with pytest.raises(moxi.UsageError, match="letter case does not tell two names apart"):
        ds.add_axis("16S", ["z"])
    for name in ("sample", "Samples"):
        with pytest.raises(moxi.UsageError, match="means the axis of the samples"):
            ds.add_matrix(name, [[1], [2]], col_ids=["z"])
    with pytest.raises(moxi.UsageError, match="there already is a matrix named 'z'"):
        ds.add_matrix("z", [[1], [2]], "z", col_ids=["z"])
    ds.add_axis("other_attached_rows", ["z"])
    with pytest.raises(moxi.UsageError, match="stand for the fields of one side"):
        ds.add_matrix("other", [[1], [2]], col_ids=["z1"])
    x = round_trip(ds, tmp_path)
    # what is changed by hand is refused when it is written
    x.trees[0].name = "16S"
    with pytest.raises(moxi.UsageError, match="a matrix and a tree have the same name but for letter case"):
        moxi.write(x, tmp_path / "y.moxi")
    x.trees[0].name = "fine"
    x.samples.fields = {"age": [1, 2], "Age": [1, 2]}
    with pytest.raises(moxi.UsageError, match="two fields of one owner have the same name but for letter case"):
        moxi.write(x, tmp_path / "y.moxi")
    path = tmp_path / "round_trip.moxi"
    moxi.add_tree(path, [2, 2, 3], axis="samples")
    assert [t.name for t in moxi.read(path).trees] == ["tree1", "tree2", "tree3"]
    assert '{"name": "tree3"}' in moxi.read(path).history["parameters"][0]


def test_names():
    assert all(hasattr(moxi, name) for name in moxi.__all__)
    assert issubclass(moxi.MoxiError, ValueError) and moxi.MoxiError.__module__ == "moxi"
    assert issubclass(moxi.UnsupportedError, moxi.MoxiError) and moxi.UnsupportedError.__module__ == "moxi"
    assert lists(1).dtype == object
