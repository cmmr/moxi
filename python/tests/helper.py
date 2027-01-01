"""Shared by the tests."""

import datetime
import importlib.util
from pathlib import Path

import numpy as np

import moxi

ROOT = Path(__file__).resolve().parents[2]
TESTDATA = ROOT / "testdata"
STUDIES = sorted((TESTDATA / "moxi").glob("*.moxi"))
HMP50 = ROOT / "r" / "inst" / "extdata" / "hmp50.moxi"

HAS_PANDAS = importlib.util.find_spec("pandas") is not None
HAS_SCIPY = importlib.util.find_spec("scipy") is not None

FIXED = np.datetime64("2026-01-02T03:04:05.678901", "us")
CLEF = "\U0001d11e"


def masked(values, dtype, at=1):
    """An array with a missing element."""
    a = np.ma.MaskedArray(np.array(values, dtype=dtype))
    a[at] = np.ma.masked
    return a


def lists(*items):
    out = np.empty(len(items), dtype=object)
    for i, v in enumerate(items):
        out[i] = v
    return out


def plain(v):
    """Anything as nested lists and strings that show every detail, so that
    two of them can be compared."""
    if isinstance(v, moxi.Dataset):
        return {k: plain(getattr(v, k)) for k in (
            "version", "attributes", "axes", "matrices", "trees", "hierarchies", "history", "history_info")}
    if isinstance(v, (moxi.Axis, moxi.Matrix, moxi.Tree, moxi.Hierarchy, moxi.FieldInfo)):
        return {"class": type(v).__name__, **{k: plain(x) for k, x in vars(v).items()}}
    if isinstance(v, moxi.Enum):
        return ["enum", v.levels, v.ordered, plain(v.codes)]
    if isinstance(v, moxi.Ref):
        return ["ref", v.axis, plain(v.index)]
    if isinstance(v, moxi.CSR):
        return ["csr", v.shape, plain(v.data), v.indices.tolist(), v.indptr.tolist()]
    if type(v).__name__ == "csr_array":
        return ["csr", v.shape, plain(v.data), v.indices.tolist(), v.indptr.tolist()]
    if isinstance(v, np.ndarray):
        mask = np.ma.getmaskarray(v)
        data = np.asarray(v)
        cells = [None if m else plain(x) if data.dtype == object else str(x) for x, m in zip(data.ravel(), mask.ravel())]
        return [data.dtype.name, data.shape, isinstance(v, np.ma.MaskedArray), cells]
    if type(v).__name__ == "DataFrame":
        return ["frame", list(v.index), {c: [str(v[c].dtype), [str(x) if not isinstance(x, np.ndarray) else plain(x) for x in v[c]]]
                                         for c in v.columns}]
    if isinstance(v, dict):
        return {k: plain(x) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [type(v).__name__, [plain(x) for x in v]]
    return [type(v).__name__, repr(v)]


def as_read(v):
    """An array as read() returns it: integers of any width as int64, or uint64
    if they need it, and floats as float64. Lists hold such arrays."""
    if not isinstance(v, np.ndarray):
        return v
    if v.dtype == object:
        return lists(*(as_read(x) for x in v))
    present = np.ma.compressed(v)
    if v.dtype.kind in "iu":
        return v.astype(np.uint64 if present.size and int(present.max()) >= 2 ** 63 else np.int64)
    return v.astype(np.float64) if v.dtype.kind == "f" else v


def round_trip(ds, folder, pandas=False, sparse=False, float32=False, **options):
    path = Path(folder) / "round_trip.moxi"
    options.setdefault("file_written", ds.attributes.get("file_written", FIXED))
    options.setdefault("file_writer", ds.attributes.get("file_writer", "tests 1.0"))
    sha256 = moxi.write(ds, path, **options)
    out = moxi.read(path, pandas=pandas, sparse=sparse, float32=float32)
    assert out.sha256 == sha256
    return out


SAMPLES = ["s1", "s2", "s\u00e93", "s4", 's"5"', "s\t6"]
ASVS = ["a", "b", "c", "d", "e"]


def sample_fields():
    """One field of every type, with missing values."""
    E, R = moxi.Enum, moxi.Ref
    na = None
    return {
        "flag": masked([1, 0, 1, 1, 0, 0], bool),
        "int8": masked([-128, 0, 127, 1, 2, 3], np.int8),
        "int16": masked([-32768, 0, 32767, 1, 2, 3], np.int16),
        "int32": masked([-2 ** 31, 0, 2 ** 31 - 1, 1, 2, 3], np.int32),
        "int64": masked([-2 ** 63, 0, 2 ** 63 - 1, 1, 2, 3], np.int64),
        "uint8": masked([0, 0, 255, 1, 2, 3], np.uint8),
        "uint16": masked([0, 0, 65535, 1, 2, 3], np.uint16),
        "uint32": masked([0, 0, 2 ** 32 - 1, 1, 2, 3], np.uint32),
        "uint64": masked([0, 0, 2 ** 64 - 1, 1, 2, 3], np.uint64),
        "float32": masked([0.1, 0, np.nan, np.inf, -np.inf, -0.0], np.float32),
        "float64": masked([0.1, 0, np.nan, 1e300, -np.inf, -0.0], np.float64),
        "whole": np.arange(6.0),
        "wide": np.arange(6),
        "text": lists("", na, "caf\u00e9", CLEF, 'say "hi"\\', "tab\tnew\nline"),
        "na_text": lists("NA", na, "nan", na, "None", "b"),
        "group": E([0, -1, 1, 0, 0, 1], ["b", "a", "unused"]),
        "dose": E([0, -1, 2, 0, 1, 1], ["low", "mid", "high"], ordered=True),
        "day": np.array(["1969-12-31", "NaT", "2026-02-28", "1970-01-01", "0001-01-01", "9999-12-31"], "M8[D]"),
        "moment": np.array(["1969-12-31T23:59:59.999999", "NaT", "2026-01-02T03:04:05.678901", "1970-01-01",
                            "0001-01-01", "9999-12-31T23:59:59.999999"], "M8[us]"),
        "twin": R([1, -1, 0, 3, 3, 5], "samples"),
        "best": R(masked([4, 0, 0, 1, 1, 4], np.uint64), "asv"),
        "large": masked([2 ** 31, 0, -2 ** 31 - 1, 70000, 2, 3], np.int64),
        "tags": lists(lists("a", na), na, lists(), lists("b"), lists(CLEF + '"'), lists("c")),
        "numbers": lists(np.array([1, 2, 3], np.int16), na, np.array([], np.int16), masked([7, 0], np.int16),
                         np.array([300], np.int16), np.array([5], np.int16)),
        "singles": lists(np.array([0.5, np.nan], np.float32), na, np.array([], np.float32), np.array([0.1], np.float32),
                         np.array([1], np.float32), np.array([2], np.float32)),
        "kinds": lists(E([0], ["p", "q"]), na, E([], ["p", "q"]), E([1], ["p", "q"]), E([-1, 0], ["p", "q"]), E([1, 0], ["p", "q"])),
        "days": lists(np.array(["2020-01-01"], "M8[D]"), na, np.array([], "M8[D]"), np.array(["NaT"], "M8[D]"),
                      np.array(["1900-01-01"], "M8[D]"), np.array(["2020-02-29"], "M8[D]")),
        "pointers": lists(R([0, 4], "asv"), na, R([], "asv"), R([1], "asv"), R([2], "asv"), R([-1], "asv")),
        "empty": lists(na, na, lists(), lists(), lists(), lists()),
    }


def full_dataset():
    """A dataset that uses every part of the format."""
    Info, E = moxi.FieldInfo, moxi.Enum
    why = E([-1, 1, -1, -1, -1, -1], ["not_applicable", "not_collected"])
    ds = moxi.Dataset(samples=moxi.Axis(SAMPLES, sample_fields()))
    ds.attributes = {
        "title": "Everything", "data_owner": ["One Lab"], "data_citation": ["doi:1", "doi:2"], "identifier": "id \u00e9",
        "default": "counts", "comment": None,
        "test:flag": np.ma.masked_array(False, mask=True), "test:true": True, "test:int": 5, "test:small": np.int8(-5),
        "test:one": np.array([5], np.uint8), "test:none": np.array([], np.int32), "test:double": masked([1, 0, np.nan], float),
        "test:big": 2 ** 64 - 1, "test:nan": float("nan"), "test:single": np.float32(0.1),
        "test:level": E(1, ["a", "b"]), "test:levels": E([1, -1], ["a", "b"]), "test:day": datetime.date(2026, 1, 1),
        "test:time": FIXED, "test:never": np.datetime64("NaT", "D"), "test:ref": moxi.Ref(2, "asv"),
        "test:when": np.array(["2026-01-01"], "M8[D]"), "test:words": ["x", None, "y"],
        "test:lists": lists(np.array([1, 2]), None, np.array([], np.int64)),
    }
    one_list = np.empty((), dtype=object)
    one_list[()] = lists("x", "y")
    ds.attributes["test:list"] = one_list
    ds.samples.attributes = {"description": "the samples", "test:size": 6}
    ds.samples.field_info = {
        "int8": Info(reason=why, attributes={"unit": "years", "description": "age", "test:range": np.array([-128, 127], np.int8)}),
        "moment": Info(attributes={"tz": "America/Chicago"}),
        "empty": Info(type=("list", "integer"))}
    ds.history = {
        "time": FIXED + np.arange(2), "tool": lists("dada2", None), "version": lists("1.30", "2"),
        "action": lists("denoise", "tree"), "parameters": lists('{"maxEE":2}', None)}
    ds.history_info = {"tool": Info(reason=E([-1, 0], ["not_provided"]), attributes={"description": "program"})}

    ds.add_axis("asv", ASVS, feature=True, attributes={"feature_type": "asv", "target_gene": "16S rRNA"}, fields={
        "Kingdom": lists("Bacteria", "Bacteria", "Archaea", None, "Bacteria"),
        "Phylum": E([0, 1, -1, -1, 0], ["Bacillota", "Bacteroidota", "Other"]),
        "Kingdom confidence": masked([0.99, 0.5, 0.25, 0, 1], float, 3),
        "sequence": lists("ACGT", "ACGA", "TTGA", "GGCC", "ACGT")})
    ds.add_axis("component", ["PC1", "PC2"], feature=False)
    ds.add_hierarchy(["Kingdom", "Phylum"], confidence=["Kingdom confidence", None], attributes={"source": "SILVA", "version": "138.1"})
    #  ((a,b)x,(c,d)y); e is not in the tree
    ds.add_tree([5, 5, 6, 6, 8, 7, 7, 8], length=masked([0.1, 0.25, 0, 2, 0, 0.5, 1.5, 0.75], float, 6), label=["x", None, "root"],
                attributes={"method": "FastTree"})
    ds.add_tree([8, 6, 6, 8, 8, 8, 7, 8], name="clusters", axis="samples", rooted=False,
                support=np.ma.masked_array(np.array([0, 0.75], np.float32), mask=[True, False]))

    counts = np.ma.zeros((4, 5), dtype=np.int64)
    counts[0, 4], counts[1, 0], counts[3, 1] = 9, 70000, 1
    counts[1, 2] = np.ma.masked
    ds.add_matrix(
        "counts", counts, "asv", row_ids=[SAMPLES[i] for i in (5, 0, 2, 3)], attributes={"value_type": "count", "unit": "reads"},
        row_fields={"run": E([0, 1, 0, 1], ["r1", "r2"]), "run_date": np.datetime64("2025-01-01") + np.arange(4)},
        row_field_info={"run": Info(attributes={"description": "sequencing run"})},
        col_fields={"kept": masked([1, 0, 0, 1, 1], bool)})
    intensity = np.ma.masked_array(np.array(
        [[1.5, np.inf], [0, -np.inf], [np.nan, 3], [-0.0, 4], [1e300, 5], [0.1, 6]]), mask=False)
    intensity[1, 0] = np.ma.masked
    ds.add_matrix("intensity", intensity, "asv", col_ids=["d", "b"],
                  attributes={"run_date": datetime.date(2025, 3, 4), "test:scale": 2.5, "depth": 1000})
    ds.add_matrix("float32", np.full((6, 1), 0.1), "asv", col_ids=["d"], type="float32")
    ds.add_matrix("coordinates", np.arange(12.0).reshape(6, 2), "component")
    member = np.zeros((6, 5), dtype=bool)
    member[0, 0] = member[0, 1] = member[5, 4] = True
    ds.add_matrix("member", member, "asv")
    ds.add_matrix("member_na", np.ma.masked_array(member, mask=np.arange(30).reshape(6, 5) == 12), "asv")
    p = np.array([[1, 2], [2, 2], [3, 9], [4, 9], [5, 1], [6, 0.0]])
    ds.add_matrix("distance", np.sqrt(((p[:, None] - p[None]) ** 2).sum(2)), "samples")
    d = np.ma.masked_array(np.diag([4, 3, 1, 1]), mask=np.diag([0, 0, 1, 0]))
    some = [SAMPLES[i] for i in (4, 1, 2, 0)]
    ds.add_matrix("symmetric_part", d, "samples", row_ids=some, col_ids=some)
    big = np.zeros((6, 5), dtype=np.uint64)
    big[2, 3] = 2 ** 64 - 1
    ds.add_matrix("big", big, "asv")
    return ds
