"""What the rows and the columns of a matrix are, which axes have features, and the warnings about
fields that could be linked."""

import warnings

import moxi
import numpy as np
import pytest


def numbers(rows, cols):
    return np.arange(len(rows) * len(cols)).reshape(len(rows), len(cols)), {"row_ids": rows, "col_ids": cols}


def add(ds, name, rows, cols, **options):
    values, ids = numbers(rows, cols)
    return ds.add_matrix(name, values, **ids, **options)


@pytest.fixture
def base():
    ds = moxi.Dataset(samples=moxi.Axis(["s1", "s2", "s3"], {"who": np.array(["anna", "ben", "anna"], dtype=object)}))
    add(ds, "16s", ["s1", "s2", "s3"], ["a1", "a2"], col_axis="asvs")
    return ds


def axes(m):
    return m.row_axis, m.col_axis


def test_sides(base):
    assert base.axes["asvs"].feature is True
    m = add(base, "proteins", ["s3", "s1"], ["p1", "p2"])
    assert axes(m) == ("samples", "proteins_cols") and base.axes["proteins_cols"].feature is True
    values, _ = numbers(["s3", "s1"], ["p1", "p2"])
    turned = base.add_matrix("turned", values.T, row_ids=["p1", "p2"], col_ids=["s3", "s1"], col_fields={"run": [1, 2]})
    assert axes(turned) == ("samples", "proteins_cols")
    assert list(turned.row_ids) == ["s3", "s1"] and list(turned.col_ids) == ["p1", "p2"]
    np.testing.assert_array_equal(turned.values, m.values)
    assert turned.row_fields == {"run": [1, 2]} and turned.col_fields is None
    rows = base.add_matrix("rows", values.T, row_ids=["q1", "q2"], col_ids=["s3", "s1"])
    assert axes(rows) == ("samples", "rows_rows")
    # an axis that is there is used again
    assert axes(add(base, "clr", ["s1", "s2"], ["a2", "a1"])) == ("samples", "asvs")
    # the samples twice
    assert axes(add(base, "d", ["s1", "s2"], ["s2", "s1"])) == ("samples", "samples")
    # without identifiers, the rows are the samples
    assert axes(base.add_matrix("plain", np.zeros((3, 2)), "asvs")) == ("samples", "asvs")
    assert axes(add(base, "new", ["s1", "s2"], ["a1", "a9"], col_axis="others")) == ("samples", "others")


def test_sparse(base):
    sparse = pytest.importorskip("scipy.sparse")
    dense = np.array([[0, 1.5, 0], [2, 0, 3]])
    m = base.add_matrix("x", sparse.csr_matrix(dense), row_ids=["k1", "k2"], col_ids=["s1", "s2", "s3"])
    assert axes(m) == ("samples", "x_rows")
    v = m.values  # a CSR
    values = sparse.csr_matrix((v.data, v.indices, v.indptr), shape=v.shape).toarray()
    np.testing.assert_array_equal(values, dense.T)


@pytest.mark.parametrize("rows, cols, message", [
    (["s1", "s9"], ["p1", "p2"], "'s9' is not on the axis"),
    (["s1", "s2"], ["a1", "a9"], "'a9' is not on the axis 'asvs', and others are; for a new axis"),
    (["x", "y"], ["p1", "p2"], "'x' is not on the axis"),
    (["s1", "s2"], ["s1", "s3"], "both on the axis 'samples', but are not the same entries"),
    (["p1", "a1"], ["s1", "s2"], "'p1' is not on the axis 'asvs'"),
])
def test_refused(base, rows, cols, message):
    with pytest.raises(moxi.UsageError, match=message):
        add(base, "q", rows, cols)
    assert list(base.matrices) == ["16s"] and list(base.axes) == ["samples", "asvs"]


def test_several_axes(base):
    base.add_axis("otus", ["a1", "a2"])
    with pytest.raises(moxi.UsageError, match="columns are on several axes, 'asvs', 'otus'; say which with `col_axis`"):
        add(base, "q", ["s1"], ["a1"])
    assert axes(add(base, "q", ["s1"], ["a1"], col_axis="otus")) == ("samples", "otus")


def test_features(base, tmp_path):
    # runs refer to the samples, so what is measured in them are features, too
    base.add_axis("runs", ["r1", "r2"], fields={"sample": base.ref(["s1", "s1"], "samples")})
    assert axes(add(base, "raw", ["r1", "r2"], ["k1", "k2"], col_axis="metabolites")) == ("runs", "metabolites")
    assert base.axes["metabolites"].feature is True and not base.axes["runs"].feature
    base.add_axis("genes", ["g1", "g2"])
    base.add_axis("terms", ["t1"])
    assert axes(add(base, "member", ["g1", "g2"], ["t1"])) == ("genes", "terms")
    assert not base.axes["terms"].feature
    # an axis of which nobody has said what it is, and one of which somebody has
    base.add_axis("drugs", ["d1"])
    add(base, "levels", ["s1"], ["d1"])
    assert base.axes["drugs"].feature is True
    add(base, "pcoa", ["s1"], ["PC1", "PC2"], col_axis="components", feature=False)
    add(base, "pca", ["s1"], ["PC1", "PC2"])
    assert base.axes["components"].feature is False
    with pytest.raises(moxi.UsageError, match="has `feature=False` already"):
        add(base, "x", ["s1"], ["PC1"], feature=True)
    with pytest.raises(moxi.UsageError, match="both sides are the samples"):
        add(base, "x", ["s1"], ["s1"], feature=True)
    path = tmp_path / "x.moxi"
    moxi.write(base, path)
    assert {n for n, a in moxi.read(path).axes.items() if a.feature} == {"asvs", "metabolites", "drugs"}


def test_notes(base, tmp_path):
    path = str(tmp_path / "x.moxi")
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        moxi.write(base, path)
        values, ids = numbers(["p1", "p2"], ["s3", "s1"])
        moxi.add_matrix(path, "proteins", values, **ids)
    assert axes(moxi.read(path).matrices["proteins"]) == ("samples", "proteins_rows")
    with pytest.warns(UserWarning) as said:
        moxi.add_axis(path, "subjects", ["anna", "ben", "carla"])
    note, = [str(w.message) for w in said]
    assert note == f"every value of `samples.who` is an identifier of `subjects`. To link them: moxi.add_ref({path!r}, 'who', 'subjects')"
    with warnings.catch_warnings():
        warnings.simplefilter("error")  # nothing new, or linked
        moxi.add_axis(path, "drugs", ["metformin"])
        moxi.write(moxi.read(path), path)
        eval(note.split("To link them: ")[1])
        moxi.write(moxi.read(path), path)
    assert moxi.read(path).axes["samples"].fields["who"] is not None
    base.add_axis("subjects", ["anna", "ben"])
    base.add_axis("visits", ["v1"], fields={"who": np.array(["ben"], dtype=object)})
    with pytest.warns(UserWarning) as said:
        moxi.write(base, path)
    assert str(said[1].message).endswith("'who', 'subjects', axis='visits')") and len(said) == 2


def test_add_ref_finds_the_axis(base):
    base.add_axis("subjects", ["anna", "ben"])
    with pytest.raises(moxi.UsageError, match="no axis has a field 'none'"):
        base.add_ref("none", "subjects")
    base.add_axis("visits", ["v1"], fields={"who": np.array(["ben"], dtype=object), "person": np.array(["ben"], dtype=object)})
    with pytest.raises(moxi.UsageError, match="2 axes have a field 'who', 'samples', 'visits'; say which with `axis`"):
        base.add_ref("who", "subjects")
    base.add_ref("person", "subjects")
    assert base.axes["visits"].field_info["person"].ref == "subjects"
