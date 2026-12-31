"""Write the test files of section D20 of the specification.

    python tools/pyref/make_corpus.py            write testdata/{valid,invalid}
    python tools/pyref/make_corpus.py --check    compare with what is there

Every file is built by moxiref without compression. Files that break a rule are
built from a model that breaks it, or patched afterwards, with the checksums and
the hash made right again. The zstd frames are made by hand below, so the bytes
depend on nothing but this program. Reading them back, for the expected
content and as a check, does need zstd; see README.md.
"""

import copy
import hashlib
import math
import os
import shutil
import struct
import sys
import zlib

import moxiref as mx
from moxiref import NONE, array

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))
TARGET = os.path.join(ROOT, "testdata")
FILES = []      # (path without ending, result, section, what it shows, bytes)

NAMES, BLOCK, ARRAY, AXIS, FIELD, MATRIX, CHUNK, TREE, HIERARCHY, LEVEL, \
    ATTR = range(1, 12)


# ---------------------------------------------------------------------------
# Models
# ---------------------------------------------------------------------------

def attr(key, value, owner_type="file", owner=0, scalar=True):
    return {"key": key, "owner_type": owner_type, "owner": owner,
            "scalar": scalar, "value": value}


def text(*values):
    return array("string", values)


def identity():
    return [attr("file_writer", text("make_corpus 1")),
            attr("file_written", array("int64", [1766448000000000],
                                       "datetime"))]


def base(n=3, **parts):
    """A sample axis with n entries, what every file has, and the given
    parts."""
    m = {"version": list(mx.VERSION),
         "axes": [axis("sample", n, False, "S")],
         "fields": [], "matrices": [], "trees": [], "hierarchies": [],
         "attributes": identity()}
    m.update(parts)
    return m


def axis(name, n, feature=True, stem="F"):
    return {"name": name, "feature": feature,
            "ids": ["%s%d" % (stem, i + 1) for i in range(n)]}


def field(name, values, owner_type="axis", owner=0, reason=None):
    return {"name": name, "owner_type": owner_type, "owner": owner,
            "values": values, "reason": reason}


def enum(data, levels, type="uint8", ordered=False):
    return array(type, data, "enum", levels=levels, ordered=ordered)


def ref(data, ax):
    return array("uint32", data, "ref", axis=ax)


def ints(*data):
    return array("int8", data)


def tree(name, ax, parent, rooted=True, length=None, label=None,
         support=None):
    return {"name": name, "axis": ax, "rooted": rooted,
            "parent": array("uint32", [NONE if p is None else p
                                       for p in parent]),
            "length": length and array("float64", length),
            "label": label and array("string", label),
            "support": support and array("float64", support)}


def hierarchy(name, ax, *levels):
    return {"name": name, "axis": ax, "levels": [
        {"field": f, "confidence": c} for f, c in levels]}


COUNTS = [[0, 5, None, 0], [0, 0, 0, 0], [1, 0, 0, 7]]


def small():
    """One of everything, to break one thing in."""
    m = base()
    m["axes"].append(axis("asv", 4))
    m["fields"] = [
        field("age", ints(34, None, 61),
              reason=enum([None, 0, None], ["not_collected"])),
        field("site", enum([0, 1, 0], ["gut", "skin"])),
        field("phylum", text("Bacillota", "Bacillota", None, "Bacteroidota"),
              owner=1),
        field("genus", text("Bacillus", None, None, "Bacteroides"), owner=1),
        field("conf", array("float64", [0.5, 1.0, None, 0.75]), owner=1),
        field("batch", ints(1, 1, 2), "matrix_rows"),
        field("tool", text("a", "b"), "history")]
    m["matrices"] = [
        mx.make_matrix("counts", 0, 1, COUNTS, "uint8", layout="sparse",
                       max_entries=2),
        mx.make_matrix("dist", 0, 0, [[0, 1, 2], [1, 0, 3], [2, 3, 0]],
                       "uint8", layout="dense", symmetric=True)]
    m["trees"] = [tree("phylogeny", 1, [4, 4, 5, None, 5, None],
                       length=[.1, .2, .3, None, .05, None],
                       label=["n1", None], support=[0.9, None])]
    m["hierarchies"] = [hierarchy("taxonomy", 1, (2, None), (3, 4))]
    m["attributes"] += [
        attr("feature_type", text("asv"), "axis", 1),
        attr("unit", text("years"), "field", 0),
        attr("value_type", text("count"), "matrix", 0),
        attr("method", text("by hand"), "tree", 0),
        attr("source", text("none"), "hierarchy", 0)]
    return m


# ---------------------------------------------------------------------------
# Bytes
# ---------------------------------------------------------------------------

def stamped(data):
    """The file with the right hash (section D4.1)."""
    data = bytes(data)[:-32]
    return data + hashlib.sha256(data).digest()


class Patch:
    """An uncompressed file whose bytes can be changed. done() makes the
    checksums and the hash right again."""

    def __init__(self, model):
        self.buf = bytearray(mx._build(model, codec="none"))
        self.trailer = len(self.buf) - 80
        self.dir, _, self.dir_size = struct.unpack_from("<QQQ", self.buf,
                                                        self.trailer)
        self.tables = {}
        for i in range(11):
            at = self.dir + 8 + 24 * i
            tid, _, size, count, off = struct.unpack_from("<HHIQQ", self.buf,
                                                          at)
            self.tables[tid] = at, size, count, self.dir + off

    def at(self, table, i, offset):
        _, size, count, off = self.tables[table]
        return off + range(count)[i] * size + offset

    def get(self, table, i, offset, fmt="I"):
        return struct.unpack_from("<" + fmt, self.buf,
                                  self.at(table, i, offset))[0]

    def set(self, table, i, offset, fmt, value):
        struct.pack_into("<" + fmt, self.buf, self.at(table, i, offset), value)
        return self

    def entry(self, table, offset, fmt, value):
        """A number in the table entry."""
        struct.pack_into("<" + fmt, self.buf, self.tables[table][0] + offset,
                         value)
        return self

    def raw(self, at, data):
        self.buf[at:at + len(data)] = data
        return self

    def data(self, array_no, offset, data, which=8):
        """Bytes in a block of an array: 4 = validity, 8 = data, 12 = extra."""
        at = self.get(BLOCK, self.get(ARRAY, array_no, which), 0, "Q")
        return self.raw(at + offset, data)

    def fewer(self, table, n):
        """Only the first n records of a table, and their names."""
        order = (AXIS, FIELD, MATRIX, TREE, HIERARCHY, ATTR)
        if table in order:
            _, _, size, off = self.tables[NAMES]
            names = bytes(self.buf[off:off + size]).split(b"\0")[:-1]
            k = sum(self.tables[t][2] for t in order[:order.index(table)])
            del names[k + n:k + self.tables[table][2]]
            left = b"".join(x + b"\0" for x in names)
            self.raw(off, left.ljust(size, b"\0"))
            self.entry(NAMES, 8, "Q", len(left))
        return self.entry(table, 8, "Q", n)

    def done(self, crcs=True):
        if crcs:
            for i in range(self.tables[BLOCK][2]):
                off, size = self.get(BLOCK, i, 0, "Q"), self.get(BLOCK, i, 8,
                                                                 "Q")
                if off + size <= self.trailer:
                    self.set(BLOCK, i, 24, "I",
                             zlib.crc32(self.buf[off:off + size]))
        d = self.buf[self.dir:self.dir + self.dir_size]
        struct.pack_into("<I", self.buf, self.trailer + 24, zlib.crc32(d))
        return stamped(self.buf)


def xxh64(data):
    """The checksum of a zstd frame, for less than 32 bytes."""
    p1, p2, p3, p4, p5 = (11400714785074694791, 14029467366897019727,
                          1609587929392839161, 9650029242287828579,
                          2870177450012600261)
    mask = (1 << 64) - 1

    def rot(x, n):
        return ((x << n) | (x >> (64 - n))) & mask
    assert len(data) < 32
    h = (p5 + len(data)) & mask
    while len(data) >= 8:
        k = rot(int.from_bytes(data[:8], "little") * p2 & mask, 31) * p1 & mask
        h, data = (rot(h ^ k, 27) * p1 + p4) & mask, data[8:]
    if len(data) >= 4:
        h ^= int.from_bytes(data[:4], "little") * p1 & mask
        h, data = (rot(h, 23) * p2 + p3) & mask, data[4:]
    for b in data:
        h = rot(h ^ (b * p5 & mask), 11) * p1 & mask
    h = (h ^ h >> 33) * p2 & mask
    h = (h ^ h >> 29) * p3 & mask
    return h ^ h >> 32


def frame(data, header=None, rle=False, checksum=False):
    """A zstd frame of one block, stored as it is, or repeated when all bytes
    are the same (RFC 8878). The usual header has a window of 8 KiB and a
    content size of 4 bytes."""
    if header is None:
        header = bytes([0x84 if checksum else 0x80, 0x18]) + \
            struct.pack("<I", len(data))
    if rle:
        assert len(set(data)) == 1
        block = (len(data) << 3 | 1 << 1 | 1).to_bytes(3, "little") + data[:1]
    else:
        block = (len(data) << 3 | 1).to_bytes(3, "little") + data
    out = b"\x28\xb5\x2f\xfd" + header + block
    if checksum:
        out += struct.pack("<I", xxh64(data) & 0xFFFFFFFF)
    return out


class CodedWriter(mx._Writer):
    """A writer that stores blocks as the caller says. `how` maps the number
    of a block to a function that gives (stored bytes, codec, filter,
    item_size, decoded_size) for its data; "dir" is the directory."""

    def __init__(self, how):
        super().__init__("none", 0)
        self.how, self.now = how, None

    def add_block(self, data, filt=0, item=1):
        self.now = len(self.records[BLOCK])
        try:
            return super().add_block(data, filt, item)
        finally:
            self.now = "dir"

    def block_descriptor(self, data, filt=0, item=1):
        make = self.how.get(self.now)
        if make is None:
            return super().block_descriptor(data, filt, item)
        self.out += bytes(-len(self.out) % 8)
        stored, codec, filt, item, size = make(data)
        d = (len(self.out), len(stored), size, zlib.crc32(stored), codec, filt,
             item, 0)
        self.out += stored
        return d


def coded(model, how):
    return CodedWriter(how).build(model)


def filtered(filt, item, codec=0, **options):
    def make(data):
        work = mx._delta(data, item) if filt == 2 else data
        if filt:
            work = mx._shuffle(work, item)
        return (frame(work, **options) if codec else work, codec, filt, item,
                len(data))
    return make


def one_block(stored, decoded):
    """For a block of any content: these bytes, said to be zstd."""
    return lambda data: (stored, 1, 0, 1, decoded)


def data_block(model, array_no):
    """The number of the data block of an array of the model."""
    return Patch(model).get(ARRAY, array_no, 8)


# ---------------------------------------------------------------------------
# Valid files
# ---------------------------------------------------------------------------

def valid(name, section, what, data):
    if isinstance(data, dict):
        data = mx._build(data, codec="none")
    FILES.append(("valid/" + name, "valid", section, what, data))


def make_valid():
    valid("minimal", "D8.1", "a sample axis with one entry, and the two "
          "attributes that every file has", base(1))
    valid("no_samples", "D8.1", "an axis without entries", base(0))

    top = [("int8", -2**7, 2**7 - 1), ("int16", -2**15, 2**15 - 1),
           ("int32", -2**31, 2**31 - 1), ("int64", -2**63, 2**63 - 1),
           ("uint8", 0, 2**8 - 1), ("uint16", 0, 2**16 - 1),
           ("uint32", 0, 2**32 - 1), ("uint64", 0, 2**64 - 1)]
    m = base(10)
    for t, lo, hi in top:
        m["fields"].append(field(t, array(t, [lo, hi, 0, 1, None, 2, 3, 100,
                                              None, hi])))
    inf, nan = math.inf, math.nan
    m["fields"] += [
        field("float32", array("float32", [
            3.4028234663852886e38, 2.0**-149, -0.0, 0.0, None, nan, inf, -inf,
            0.5, 1.0])),
        field("float64", array("float64", [
            1.7976931348623157e308, 5e-324, -0.0, 0.0, None, nan, inf, -inf,
            0.1, 3.0])),
        field("bool", array("bool", [True, False, None, True, True, False,
                                     False, True, None, True]))]
    valid("numbers", "F7.2", "every numeric type and bool, with the smallest "
          "and largest values, missing values, NaN, infinities and negative "
          "zeros", m)

    m = base(8, fields=[
        field("text", text("", "a", None, "tab\tline\nend", '"quoted" \\',
                           chr(0xE9) + chr(0x6F22) + chr(0x1F9EC), "\x01\x7f",
                           "x" * 300)),
        field("all missing", text(*[None] * 8)),
        field("all empty", text(*[""] * 8)),
        field(chr(0x6F22) + " " + chr(0xE9), text(*"abcdefgh"))])
    m["axes"][0]["ids"][3] = chr(0x1F9EC)
    valid("strings", "F7.2", "text: empty, missing, long, control characters, "
          "and characters of one to four bytes, also in a name and an "
          "identifier", m)

    m = base(5)
    m["axes"].append(axis("gene", 3))
    m["fields"] = [
        field("enum8", enum([0, 2, None, 0, 1], ["b", "a", "c", "unused",
                                                 ""])),
        field("enum16", enum([1, 0, None, 1, 1], ["x", "y"], "uint16")),
        field("enum32", enum([1, 0, None, 1, 1], ["low", "high"], "uint32",
                             True)),
        field("no levels", enum([None] * 5, [])),
        field("date", array("int32", [0, -719529, 20445, None, -1], "date")),
        field("datetime", array("int64", [0, -1, 1766448000123456, None,
                                          -2**62], "datetime")),
        field("same axis", ref([4, 3, None, 1, 0], 0)),
        field("other axis", ref([2, 2, None, 0, 1], 1))]
    valid("logical_types", "F7.4", "enums with codes of each width, ordered, "
          "with unused and with no levels; dates and times before 1970; refs "
          "to the same and to another axis", m)

    m = base(4)
    m["fields"] = [field(name, array("list", [2, None, 0, 1], child=c))
                   for name, c in (
        ("int16", array("int16", [1, None, -3])),
        ("string", text("a", None, "")),
        ("bool", array("bool", [True, None, False])),
        ("enum", enum([1, 0, None], ["p", "q"])),
        ("date", array("int32", [1, 2, 3], "date")),
        ("ref", ref([3, None, 0], 0)))]
    m["fields"].append(field("no items", array(
        "list", [None, 0, 0, None], child=array("float32", []))))
    valid("lists", "F7.2", "lists of numbers, strings, bools, enums, dates and "
          "refs; empty and missing lists, and missing items", m)

    m = base(9, fields=[
        field("all", array("int32", [None] * 9)),
        field("last", array("uint8", [1] * 8 + [None])),
        field("none", array("uint8", [0, 1, 2, 3, 4, 5, 6, 7, None]))])
    p = Patch(m)
    p.data(3, 0, b"\xff\x01", 4).set(ARRAY, 3, 32, "Q", 0)
    valid("missing", "F7.3", "all elements missing, only the last one, and a "
          "validity bitmap although nothing is missing", p.done())

    valid("reasons", "F9.4", "reasons for missing values, and a value that is "
          "missing for no given reason", base(4, fields=[
              field("age", ints(34, None, None, None), reason=enum(
                  [None, 0, 1, None], ["not_collected", "restricted_access"]))
          ]))

    m = base(2)
    m["axes"] += [axis("gene", 2), axis("component", 1, False, "PC"),
                  axis("empty", 0, False), axis("Gene", 2),
                  axis("person", 2, False, "P"),
                  axis("nobody", 0, False), axis("visit", 3, False, "V")]
    m["fields"] = [field("of", ref([1, None, 0], 5), owner=7)]
    m["attributes"].append(attr("subject_key", text("of"), "axis", 7))
    m["matrices"] = [mx.make_matrix("gene", 0, 1, [[1, 2], [3, 4]], "uint8")]
    valid("axes", "F8.1", "axes of features and axes of other things, some "
          "without entries, names that differ only in case, and a matrix with "
          "the name of an axis", m)

    # matrices
    cells = [[1, 0, None, 3], [0, 0, 0, 0], [2, 1, 0, None]]
    for layout in ("dense", "sparse"):
        m = base()
        m["axes"].append(axis("asv", 4))
        for t in [t for t, _, _ in top] + ["float32", "float64", "bool"]:
            c = [[v if v is None else v > 0 if t == "bool" else v
                  for v in r] for r in cells]
            if t.startswith("float"):
                c = [[v if v is None else v / 2 for v in r] for r in c]
                c[1][0] = math.nan
            m["matrices"].append(mx.make_matrix(t, 0, 1, c, t, layout=layout))
        if layout == "sparse":
            yes = [[True, False, False, True], [False] * 4, [True] * 4]
            for name, omit in ("bool, values stored", False), \
                    ("bool, values left out", True):
                m["matrices"].append(mx.make_matrix(
                    name, 0, 1, yes, "bool", layout=layout, omit_values=omit))
        valid(layout, "F10.2", "%s matrices of every element type, with "
              "missing cells, a NaN and a row of zeros" % layout, m)

    m = base()
    m["axes"].append(axis("asv", 4))
    m["matrices"] = [mx.make_matrix(name, 0, 1, cells, "uint8", layout=layout,
                                    max_entries=size)
                     for name, layout, size in (
        ("dense, a chunk per row", "dense", 1), ("dense, two", "dense", 8),
        ("sparse, a chunk per row", "sparse", 1), ("sparse, two", "sparse",
                                                   3))]
    valid("chunks", "F10.3", "matrices in one chunk per row and in chunks of "
          "different length", m)

    m = base(4)
    full = [[0, 1.5, None, 4], [1.5, 2, 3, 0], [None, 3, 0, 5], [4, 0, 5, 1]]
    part = [[1, 2], [2, 0]]
    m["matrices"] = [
        mx.make_matrix("dense", 0, 0, full, "float64", layout="dense",
                       symmetric=True, max_entries=4),
        mx.make_matrix("sparse", 0, 0, full, "float64", layout="sparse",
                       symmetric=True, max_entries=4),
        mx.make_matrix("two samples", 0, 0, part, "uint8", layout="dense",
                       symmetric=True, row_map=array("uint32", [3, 1]),
                       col_map=array("uint32", [3, 1])),
        mx.make_matrix("not symmetric", 0, 0, [[0, 1, 2, 3]] * 4, "uint8",
                       layout="dense")]
    valid("symmetric", "F10.2", "symmetric matrices, dense and sparse, with a "
          "missing cell and in chunks; one over some of the samples, whose two "
          "maps are one array; and a matrix that is not symmetric over the "
          "same axis twice", m)

    m = base(4)
    m["axes"].append(axis("protein", 4))
    some = [[1, 0, None, 3], [None] * 4, [2, 1, 0, None], [0, 0, 0, 0]]
    for t in [t for t, _, _ in top] + ["float32", "float64", "bool"]:
        c = [[v if v is None else v > 0 if t == "bool" else v
              for v in r] for r in some]
        if t.startswith("float"):
            c = [[v if v is None else v / 2 for v in r] for r in c]
            c[1][0], c[3][3] = math.nan, -0.0
        m["matrices"].append(mx.make_matrix(t, 0, 1, c, t,
                                            layout="sparse",
                                            implicit_missing=True))
    known = [[0, 1.5, None, 0], [1.5, None, None, 0], [None, None, 0, None],
             [0, 0, None, 2]]
    m["matrices"] += [
        mx.make_matrix("bool, values left out", 0, 1,
                       [[True, None, None, True]] * 4, "bool",
                       omit_values=True, layout="sparse",
                       implicit_missing=True),
        mx.make_matrix("symmetric", 0, 0, known, "float64", symmetric=True,
                       max_entries=3, layout="sparse",
                       implicit_missing=True),
        mx.make_matrix("some rows", 0, 1, some[:2], "uint8", max_entries=1,
                       row_map=array("uint32", [3, 1]),
                       layout="sparse",
                       implicit_missing=True),
        mx.make_matrix("nothing", 0, 1, [[None] * 4] * 4, "float64",
                       layout="sparse",
                       implicit_missing=True),
        mx.make_matrix("implicit zero", 0, 1, some, "uint8",
                       layout="sparse")]
    valid("implicit_missing", "F10.2", "sparse matrices that leave out what is "
          "missing and store their zeros: of every element type, symmetric "
          "with a diagonal that is missing in part, in chunks, over some "
          "samples, and with nothing in it", m)

    m = base(4)
    m["axes"].append(axis("protein", 5))
    some = [[1, 0, None, 3, 0], [None] * 5, [0] * 5, [2, 0.5, -0.0, None, 7]]
    known[3][3] = -0.0
    ways = (("dense", False), ("sparse", False), ("sparse", True))
    for name, ax, cells, t in (("x", 1, some, "float64"),
                               ("symmetric", 0, known, "float32")):
        for layout, missing in ways:
            m["matrices"].append(mx.make_matrix(
                "%s, %s%s" % (name, layout, ", implicit missing" * missing), 0,
                ax, cells, t, layout=layout, implicit_missing=missing,
                symmetric=name == "symmetric"))
    valid("three_ways", "F10.2", "two matrices, one of them symmetric, each "
          "stored in three ways: dense, sparse without its zeros, and sparse "
          "without its missing cells; all three have the same cells, zeros, "
          "missing ones and a negative zero among them", m)

    m = base(4)
    m["axes"].append(axis("asv", 3))
    m["matrices"] = [
        mx.make_matrix("both", 0, 1, [[1, 2], [3, 4], [5, 6]], "uint8",
                       row_map=array("uint32", [2, 0, 3]),
                       col_map=array("uint32", [2, 0])),
        mx.make_matrix("all rows", 0, 1, [[1, 2, 3]] * 4, "uint8",
                       row_map=array("uint32", [0, 1, 2, 3])),
        mx.make_matrix("no rows", 0, 1, [], "uint8", n_cols=3,
                       row_map=array("uint32", []))]
    m["fields"] = [field("batch", ints(1, 1, 2), "matrix_rows"),
                   field("run_date", array("int32", [20000, None, 20001],
                                           "date"), "matrix_rows"),
                   field("drift", array("float32", [0.5, None]),
                         "matrix_cols")]
    valid("maps", "F10.1", "matrices over some entries of their axes, in "
          "another order; a map that says nothing and an empty one; fields of "
          "the rows and columns of a matrix", m)

    m = base(0)
    m["axes"] += [axis("asv", 3), axis("nothing", 0)]
    m["matrices"] = [
        mx.make_matrix(layout + suffix, r, c, [[]] * n, "int8", n_cols=k,
                       layout=layout)
        for layout in ("dense", "sparse")
        for suffix, r, c, n, k in ((", no rows", 0, 1, 0, 3),
                                   (", no columns", 1, 2, 3, 0),
                                   (", nothing", 0, 2, 0, 0))]
    valid("empty_matrices", "D10.3", "matrices without rows, which have no "
          "chunks, without columns, which have some, and without both", m)

    # trees
    m = base(4)
    m["axes"].append(axis("asv", 5))
    m["trees"] = [
        tree("full", 1, [5, 5, 6, 6, None, 7, 7, None],
             length=[1, None, 0, 2, None, -1, .5, 3],
             label=["n1", "", None], support=[95, None, None]),
        tree("star", 1, [5, 5, 5, 5, 5, None], rooted=False),
        tree("one child", 1, [None, 5, None, None, None, 6, None]),
        tree("no nodes", 1, [None] * 5, length=[None, 0, None, 0, 0]),
        tree("full", 0, [4, 4, 5, 5, 6, 6, None])]
    valid("trees", "F11.2", "trees with several children, with one child, "
          "unrooted, without internal nodes, and with tips left out; lengths, "
          "labels and support values, also missing; one name on two axes", m)

    m = base(1)
    m["axes"].append(axis("asv", 4))
    m["fields"] = [
        field("k", enum([0, 0, 1, None], ["Bacteria", "Archaea"]), owner=1),
        field("f", text("X", None, None, None), owner=1),
        field("g", text("Xa", "Yb", None, None), owner=1),
        field("kc", array("float32", [1, .5, .25, None]), owner=1),
        field("gc", array("uint8", [100, 50, None, None]), owner=1)]
    m["hierarchies"] = [
        hierarchy("taxonomy", 1, (0, 3), (1, None), (2, 4)),
        hierarchy("short", 1, (0, None))]
    valid("hierarchies", "D12", "levels that are strings and enums, with and "
          "without confidence; an entry with a genus but no family; a field "
          "in two hierarchies", m)

    m = small()
    m["attributes"] = [
        attr("data_owner", text("A", "B"), scalar=False),
        attr("default", text("dist")),
        attr("derived_from", text("0123456789abcdef" * 4), scalar=False),
        *identity(),
        attr("identifier", text(None)),
        attr("lab:bool", array("bool", [True])),
        attr("lab:list", array("list", [2], child=ints(1, 2))),
        attr("lab:lists", array("list", [2, None, 0], child=ints(1, 2)),
             scalar=False),
        attr("lab:none", array("float64", []), scalar=False),
        attr("lab:one", ints(1), scalar=False),
        attr("title", text("t")),
        attr("description", text("d"), "axis", 0),
        attr("feature_type", text("asv"), "axis", 1),
        attr("lab:ref", ref([1], 0), "axis", 1),
        attr("unit", text("years"), "field", 0),
        attr("lab:x", enum([0], ["a"]), "field", 6),
        attr("run_date", array("int32", [20000], "date"), "matrix", 0),
        attr("depth", array("float64", [0.5]), "matrix", 1),
        attr("source", text("x"), "tree", 0),
        attr("version", text("1"), "hierarchy", 0)]
    valid("attributes", "F13", "attributes of every kind of owner; single "
          "values, sequences of none, one and several, lists, and missing "
          "values; the attribute `default`", m)

    m = base(1)
    m["attributes"] += [attr("from_the_future", ints(1)),
                        attr("depth", ints(1), "axis"),
                        attr("title", ints(1), "axis")]
    m["attributes"].sort(key=lambda t: (t["owner_type"] != "file",
                                        t["key"]))
    valid("unknown_keys", "D13.1", "keys that are not registered, on the file "
          "or not for an axis: they are the user's own, of any type", m)

    m = base(1)
    m["attributes"] += [attr(key, ints(1)) for key in (
        "Title", " ", "1x", ":", "lab:X", "lab:x:y", "pH (water)",
        "a/b=[c]\\", "\u6e29\u5ea6")]
    m["attributes"].sort(key=lambda t: t["key"].encode("utf-8"))
    valid("any_key", "D13", "keys of the user: with capitals, blanks, digits, "
          "colons and other characters, and one that differs from a "
          "registered key by case", m)

    m = base(1)
    m["fields"] = [
        field("time", array("int64", [1766448000000000, None], "datetime"),
              "history"),
        field("tool", text("a", None), "history"),
        field("lab step", ints(1, 2), "history")]
    valid("history", "F14", "a history of two steps", m)

    m = base(1)
    m["fields"] = [
        field("time", array("int64", [1766448000000000, 1766448060000000,
                                      None], "datetime"), "history"),
        field("tool", text("a", "b", "c"), "history"),
        field("version", text("1.0", None, "2"), "history"),
        field("action", text("import", "distance", None), "history"),
        field("parameters", text("{}", '{"metric":"bray"}', None), "history"),
        field("citations", array("list", [2, 0, None], child=text(
            "10.1000/1", "@article{b, title={B}, year={2025}}")), "history"),
        field("inputs", array("list", [0, 2, None], child=text(
            "0123456789abcdef" * 4, "f" * 64)), "history"),
        field("environment", text('{"platform":"linux"}', None, ""),
              "history"),
        field("duration", array("float64", [0.25, None, 60]), "history"),
        field("Duration", text("short", None, None), "history")]
    valid("history_columns", "D14", "all registered columns of the history: "
          "lists of citations and of inputs, also empty and missing ones, an "
          "environment and a duration; and a column of the user whose name "
          "differs by case", m)
    m = base(1)
    m["fields"] = [field("duration", ints(1, 2), "history"),
                   field("citations", array("list", [None, None],
                                            child=text()), "history")]
    valid("history_whole_seconds", "D14", "a `duration` in integers, and "
          "`citations` of which none is known", m)

    m = {**base(2), "axes": [
        {"name": "sample", "feature": False, "ids": ["S1", "S2"]},
        {"name": "run", "feature": False, "ids": ["S1_a", "S1_b", "S2_a"]},
        axis("metabolite", 2, stem="M")]}
    m["fields"] = [field("sample", ref([0, 0, 1], 0), owner=1)]
    m["matrices"] = [
        mx.make_matrix("intensity", 1, 2, [[1.5, 2], [1.25, 2.5], [0, 3]],
                       "float64"),
        mx.make_matrix("mean", 0, 2, [[1.375, 2.25], [0, 3]], "float64")]
    valid("replicates", "U8.1", "technical replicates: an axis of runs with a "
          "ref to the samples, and a matrix of means over the samples", m)

    m = base(4)
    m["axes"] += [
        axis("asv", 3),
        {"name": "pcoa", "feature": False, "ids": ["PC1", "PC2"]},
        {"name": "wilcoxon", "feature": False, "ids": ["F2", "F3"]}]
    m["fields"] = [
        field("variance_explained", array("float64", [0.75, 0.125]), owner=2),
        field("eigenvalue", array("float64", [1.5, 0.25]), owner=2),
        field("feature", ref([1, 2], 1), owner=3),
        field("statistic", array("float64", [12.0, 7.0]), owner=3),
        field("p_value", array("float64", [0.03125, 0.5]), owner=3),
        field("p_adjusted", array("float64", [0.0625, 0.5]), owner=3)]
    m["matrices"] = [
        mx.make_matrix("counts", 0, 1, [[10, 0, 30], [5, 5, 0], [0, 80, 20],
                                        [40, 40, 20]], "uint8"),
        mx.make_matrix("bray", 0, 0, [
            [0, 0.5, 0.75, 0.25], [0.5, 0, 0.875, 0.75],
            [0.75, 0.875, 0, 0.5], [0.25, 0.75, 0.5, 0]], "float64",
            symmetric=True),
        mx.make_matrix("pcoa", 0, 2, [[-0.5, 0.25], [-0.25, -0.5],
                                      [0.5, 0.125], [0.25, 0.125]],
                       "float64")]
    m["trees"] = [tree("bray_average", 0, [4, 5, 5, 4, 6, 6, None],
                       length=[.125, .25, .25, .125, .25, .125, None])]
    m["attributes"] = [attr("default", text("counts"))] + m["attributes"] + [
        attr("computed_from", text("bray"), "axis", 2, scalar=False),
        attr("feature_type", text("component"), "axis", 2),
        attr("method", text("pcoa"), "axis", 2),
        attr("computed_from", text("counts", "rarefied"), "axis", 3,
             scalar=False),
        attr("method", text("wilcoxon"), "axis", 3),
        attr("value_type", text("count"), "matrix", 0),
        attr("computed_from", text("counts"), "matrix", 1, scalar=False),
        attr("method", text("bray_curtis"), "matrix", 1),
        attr("value_type", text("distance"), "matrix", 1),
        attr("computed_from", text("bray"), "matrix", 2, scalar=False),
        attr("method", text("pcoa"), "matrix", 2),
        attr("value_type", text("coordinate"), "matrix", 2),
        attr("computed_from", text("bray"), "tree", 0, scalar=False),
        attr("method", text("average"), "tree", 0)]
    valid("results", "U6", "distances, an ordination, a table of tests and "
          "a dendrogram, with what they were computed from; one of the "
          "matrices named there is not in the file", m)

    make_related()

    # bytes
    m = base(4, fields=[
        field("i16", array("int16", [1, 2, 300, -1])),
        field("i32", array("int32", [1, 70000, 3, -1])),
        field("f64", array("float64", [0.5, 1.5, -2.5, 0.0])),
        field("u8", array("uint8", [1, 2, 3, 4]))])
    b = [data_block(m, i) for i in range(1, 5)]
    how = {b[0]: filtered(1, 2), b[1]: filtered(2, 4), b[2]: filtered(1, 8),
           b[3]: filtered(2, 1), 0: filtered(2, 8)}
    valid("filters", "F5.2", "filters without a codec: shuffled items of 2 and "
          "8 bytes, and differences of items of 1, 4 and 8", coded(m, how))

    m = base(5, fields=[
        field("rle", array("uint8", [7] * 5)),
        field("raw", array("uint16", [1, 2, 3, 4, 5])),
        field("one segment", array("uint32", [1, 2, 3, 4, 500])),
        field("checksum", array("int16", [5, 4, 3, 2, 1])),
        field("window", array("uint8", [1, 2, 3, 4, 5])),
        field("dictionary 0", array("uint8", [1, 2, 3, 4, 5]))])
    b = [data_block(m, i) for i in range(1, 7)]
    how = {b[0]: filtered(0, 1, 1, rle=True, header=b"\x00\x18"),
           b[1]: filtered(1, 2, 1),
           b[2]: filtered(2, 4, 1, header=b"\x20\x14"),
           b[3]: filtered(1, 2, 1, checksum=True),
           b[4]: filtered(0, 1, 1, header=b"\x00\x88"),
           b[5]: filtered(0, 1, 1, header=b"\x03\x18" + bytes(4)),
           "dir": filtered(0, 1, 1)}
    valid("zstd", "D5.2", "zstd frames made by hand, also for the directory: "
          "with and without a content size, a content checksum, one segment, "
          "the largest window that is allowed, and dictionary 0", coded(m,
                                                                       how))

    # layouts of the directory and the blocks that no writer here makes
    m = base(2, fields=[field("a", ints(1, None))])
    good = Patch(m)
    d = bytes(good.buf[good.dir:good.dir + good.dir_size])
    entries, body = [], b""
    parts = {tid: [d[off - good.dir + size * i:off - good.dir + size * (i + 1)]
                   for i in range(count)]
             for tid, (_, size, count, off) in good.tables.items()}
    parts[99] = [b"abcdefgh"] * 3
    for tid in (99, *range(11, 0, -1)):         # in another order
        size = 8 if tid == 99 else good.tables[tid][1]
        if 1 < tid < 99:                        # longer records
            size += 8
            parts[tid] = [r + b"\xff" * 8 for r in parts[tid]]
        entries.append((tid, int(tid != 99), size, len(parts[tid]),
                        8 + 24 * 12 + len(body)))
        body += b"".join(parts[tid])
        body += bytes(-len(body) % 8)
    d = struct.pack("<II", 12, 0) + b"".join(
        struct.pack("<HHIQQ", *e) for e in sorted(entries)) + body
    out = bytes(good.buf[:good.dir]) + d
    out += struct.pack("<QQQIBBBB", good.dir, len(d), len(d), zlib.crc32(d),
                       0, 0, 1, 0)
    out += struct.pack("<Q", len(out) + 48) + mx.END_MAGIC + bytes(32)
    valid("later_minor_version", "D6.1", "what a later minor version may add, "
          "and a reader skips: an unknown table without the critical bit, and "
          "fields at the end of records. The tables are in another order than "
          "their entries", stamped(out))

    p = Patch(small())
    p.raw(11, b"\1\2\3\4\5")
    for table, at in ((AXIS, 1), (FIELD, 1), (MATRIX, 52), (CHUNK, 28),
                      (HIERARCHY, 12), (ATTR, 2), (ATTR, 12), (BLOCK, 31)):
        p.set(table, 0, at, "B", 1)
    p.raw(p.dir + 4, b"\1")
    valid("reserved_bytes", "D2", "reserved bytes that are not zero, in the "
          "header and in records: a reader ignores them", p.done())

    m = base(2, fields=[field("a", ints(1, None), reason=enum([None, 0],
                                                              ["r"]))])
    p = Patch(m).set(FIELD, 0, 12, "I", NONE)
    valid("unused_arrays", "D7.1", "arrays that nothing refers to",
          p.done())

    m = base(1, fields=[field("a", text(""))])
    p = Patch(m)
    p.set(BLOCK, p.get(ARRAY, 1, 12), 0, "Q", 16)
    valid("empty_block", "D5.1", "an empty block that points into another one, "
          "which is not an overlap", p.done())


def related():
    """The example of section U7.2."""
    def ids(name, n):
        return ["%s:%d" % (name, i + 1) for i in range(n)]

    def days(*data):
        return array("int32", data, "date")
    m = base(4)
    m["axes"] += [
        {"name": "subject", "feature": False, "ids": ["anna", "ben"]},
        {"name": "medication", "feature": False, "ids": ids("medication", 3)},
        {"name": "drug", "feature": False, "ids": ["D1", "D2"]}]
    m["fields"] = [
        field("subject", ref([0, 0, 1, 1], 1)),
        field("date", days(20000, 20030, 20001, None)),
        field("samp_category", enum([0, 0, 0, 1],
                                    ["sample", "negative control"])),
        field("neg_cont_type", text(None, None, None, "sterile swab")),
        field("country_of_birth", text("Ghana", None), owner=1),
        field("countries_visited", array(
            "list", [2, None], child=text("Ghana", "Peru")), owner=1),
        field("sex", enum([0, 1], ["female", "male"]), owner=1),
        field("subject", ref([0, 0, 1], 1), owner=2),
        field("drug", ref([0, 1, 0], 3), owner=2),
        field("date", days(19990, 20010, 19000), owner=2),
        field("dose", array("float64", [0.5, 250, 0.5]), owner=2),
        field("name", text("amoxicillin", "metformin"), owner=3),
        field("class", text("antibiotic", None), owner=3)]
    m["attributes"] += [
        attr("subject_key", text("subject")), attr("time_key", text("date"))]
    return m


def make_related():
    valid("related", "U7.2", "the example of the specification: subjects, "
          "their medications and the drugs, tied together by refs and by "
          "keys; no matrix", related())

    m = base(3)
    m["axes"] += [
        {"name": "person", "feature": False, "ids": ["anna", "ben"]},
        {"name": "site", "feature": False, "ids": ["pond", "well"]},
        axis("symptom", 2, False, "E"), axis("rain", 3, False, "R")]
    m["fields"] = [
        field("subject", ref([0, 1, 1], 1)),
        field("site", ref([0, 0, 1], 2)),
        field("day", ints(0, 0, 14)),
        field("subject", ref([1, 1], 1), owner=3),
        field("day", ints(2, 9), owner=3),
        field("subject", ref([0, 1, 1], 2), owner=4),
        field("day", ints(-3, 1, 2), owner=4),
        field("mm", array("float64", [4.5, 0.5, 12]), owner=4)]
    m["attributes"] += [
        attr("subject_key", text("subject")), attr("time_key", text("day")),
        *(attr("unit", text("days"), "field", i) for i in (2, 4, 6))]
    valid("related-sites", "D15.3", "two axes of subjects, people and sites: "
          "the ref of a table says which it means", m)

    m = base(3)
    m["axes"] += [
        {"name": "subject", "feature": False, "ids": ["anna", "ben"]},
        axis("biopsy", 2, False, "B"), axis("stay", 2, False, "H")]
    m["fields"] = [
        field("subject", ref([0, 1, None], 1)),
        field("visit", enum([1, 0, 1], ["before", "after"], ordered=True)),
        field("of", ref([2, 0], 0), owner=2),
        field("stage", ints(1, 3), owner=2),
        # not what the key of the file means, which is a name
        field("subject", text("knee", "hip"), owner=3),
        field("patient", ref([1, 1], 1), owner=3),
        field("from", array("int64", [0, 1766448000000000], "datetime"),
              owner=3)]
    m["attributes"] += [
        attr("subject_key", text("subject")), attr("time_key", text("visit")),
        attr("time_key", text(None), "axis", 2),
        attr("subject_key", text("patient"), "axis", 3),
        attr("time_key", text("from"), "axis", 3)]
    valid("keys", "D15.3", "keys on the file, and on an axis that differs from "
          "it; a table that belongs to samples, by a ref; a time that is an "
          "enum; a key whose value is missing", m)

    m = related()
    m["fields"] += [field("subject", text("throat", "blood"), owner=3),
                    field("date", text("1928", None), owner=3)]
    m["fields"].sort(key=lambda f: (f["owner_type"] != "axis", f["owner"]))
    m["attributes"] += [attr("subject_key", text(None), "axis", 3),
                        attr("time_key", text(None), "axis", 3)]
    valid("no_key", "D15.3", "an axis says with missing values that it has "
          "none of the keys of the file, although it has fields of these "
          "names, which are text", m)

    m = base(3)
    m["axes"] += [axis("run", 2, False, "R"), axis("blank", 2, False, "B"),
                  axis("plate", 2, False, "P")]
    m["fields"] = [
        field("batch", ref([0, 0, 1], 1)),
        field("machine", text("NextSeq", None), owner=1),
        field("batch", text("1", "2"), owner=2),
        field("batch", ints(1, 2), owner=3),
        field("kit", enum([1, 0], ["a", "b"]), owner=3)]
    m["attributes"] = [attr("batch_key", text("batch")), *m["attributes"],
                        attr("batch_key", text("kit"), "axis", 3)]
    valid("batches", "D15.3", "`batch_key` names a ref to a table of the "
          "batches, a string whose values look like numbers, and on another "
          "axis an enum", m)

    m = base(3)
    m["axes"] += [axis("strain", 2, stem="B")]
    m["fields"] = [
        field("strain", ref([1, 0, 1], 1)), field("first", ref([0, 1, 0], 0)),
        field("parent", ref([None, 0], 1), owner=1)]
    m["attributes"] = [attr("batch_key", text("first")), *m["attributes"],
                       attr("subject_key", text("strain")),
                       attr("subject_key", text("parent"), "axis", 1)]
    valid("keys_to_any_axis", "D15.3", "`subject_key` names a ref to an axis of "
          "features, and on that axis a ref to itself; `batch_key` names a ref "
          "to the samples", m)

    for name, what, values in (
            ("subject_is_text", "a string", text("anna", "ben", "anna")),
            ("subject_is_an_enum", "an enum", enum([0, 1, 0], ["anna", "ben"]))):
        m = base(3)
        m["fields"] = [field("subject", values)]
        m["attributes"] = [*m["attributes"], attr("subject_key", text("subject"))]
        valid(name, "D15.3", "`subject_key` names a field that is " + what +
              ": subjects with no table of their own", m)


# ---------------------------------------------------------------------------
# Files that a reader must refuse
# ---------------------------------------------------------------------------

def invalid(name, section, what, data, result="invalid"):
    if isinstance(data, dict):
        data = mx._build(data, codec="none")
    elif isinstance(data, Patch):
        data = data.done()
    FILES.append(("invalid/" + name, result, section, what, data))


def unsupported(name, what, data):
    invalid(name, "D1", what, data, "unsupported")


def make_frame_errors():
    """Sections D3 to D6."""
    good = bytes(Patch(small()).buf)
    invalid("magic", "D3", "the first bytes are wrong", stamped(
        b"\x09" + good[1:]))
    invalid("line_ends", "D3", "a transfer turned CR LF into LF",
            stamped(good[:5] + b"\n\x1a\n\0" + good[9:]))
    invalid("end_magic", "D4", "the end magic is wrong", stamped(
        good[:-40] + b"\x89MOXIENE" + good[-32:]))
    invalid("cut_short", "D4", "the last 8 bytes are lost", good[:-8])
    invalid("only_a_header", "D4", "nothing follows the header", good[:16])
    invalid("trailing_bytes", "D4", "8 bytes follow the file",
            good + bytes(8))
    invalid("file_size", "D4", "file_size is 8 less than the length",
            stamped(good[:-48] + struct.pack("<Q", len(good) - 8) +
                    good[-40:]))
    invalid("hash", "D4.1", "one bit of the hash is wrong",
            good[:-1] + bytes([good[-1] ^ 1]))
    invalid("changed_byte", "D4.1", "a reserved byte of the header was changed "
            "after the hash was computed", good[:12] + b"\1" + good[13:])

    p = Patch(base(4, fields=[field("a", array("int32", [1, 2, 3, 4])),
                              field("b", array("uint8", [1, 2, 3, 4]))]))
    a = p.get(ARRAY, 1, 8)

    def block(name, section, what, *sets, no=a, **options):
        q = copy.deepcopy(p)
        for at, fmt, v in sets:
            q.set(BLOCK, no, at, fmt, v)
        invalid(name, section, what, q.done(**options))
    at = p.get(BLOCK, a, 0, "Q")
    block("block_not_aligned", "D5.1", "the offset of a block is not a multiple "
          "of 8", (0, "Q", at + 4))
    block("block_in_the_header", "D5.1", "a block begins in the header",
          (0, "Q", 8))
    block("block_outside", "D5.1", "a block ends after the end of the file",
          (0, "Q", 1 << 40))
    block("block_size_overflow", "D5.1", "the end of a block does not fit in 64 "
          "bits", (0, "Q", 2**64 - 8))
    block("blocks_overlap", "D5.1", "two blocks overlap",
          (0, "Q", p.get(BLOCK, a - 1, 0, "Q")))
    block("block_checksum", "D5.1", "the CRC-32 of a block is wrong",
          (24, "I", 1), crcs=False)
    block("item_size", "D5.1", "item_size is 3", (29, "B", 1), (30, "B", 3))
    block("item_size_without_filter", "D5.1", "item_size is 4 without a filter",
          (30, "B", 4))
    q = Patch(base(3, fields=[field("a", array("uint8", [1, 2, 3]))]))
    q.set(BLOCK, q.get(ARRAY, 1, 8), 29, "B", 1)
    q.set(BLOCK, q.get(ARRAY, 1, 8), 30, "B", 2)
    invalid("items_do_not_fit", "D5.1", "decoded_size is not a multiple of "
            "item_size", q)
    m = base(3, fields=[field("a", array("uint8", [1, 2, 3]))])
    q = Patch(m)
    b = q.get(ARRAY, 1, 8)
    q.set(BLOCK, b, 16, "Q", 4)
    invalid("sizes_differ_without_codec", "D5.2", "stored_size and decoded_size "
            "differ without a codec", q)
    q = Patch(base(1, fields=[field("a", text(""))]))
    q.set(BLOCK, q.get(ARRAY, 1, 12), 28, "B", 1)
    invalid("empty_block_with_codec", "D5.1", "a block with decoded_size 0 has "
            "a codec", q)
    # Two numbers of 8 bytes become the last two of four numbers of 4 bytes.
    q = Patch(base(2, fields=[field("a", array("int64", [1, 2]))]))
    b = q.get(ARRAY, 1, 8)
    q.set(BLOCK, b, 0, "Q", q.get(BLOCK, b, 0, "Q") + 8)
    q.set(BLOCK, b, 8, "Q", 8).set(BLOCK, b, 16, "Q", 8)
    q.set(ARRAY, 1, 0, "B", 4)
    invalid("gap_between_blocks", "D5.1", "there are 8 bytes between two blocks",
            q)

    m = base(4, fields=[field("a", array("uint8", [0] * 4))])
    zeros = bytes(4)
    for name, what, stored in (
            ("zstd_garbage", "a zstd block is not a zstd frame", b"\1" * 12),
            ("zstd_cut_short", "a zstd frame is cut short",
             frame(zeros)[:-1]),
            ("zstd_two_frames", "a zstd block has two frames",
             frame(zeros, b"\x00\x18") + frame(zeros, b"\x00\x18")),
            ("zstd_skippable", "a zstd block is a skippable frame",
             b"\x50\x2a\x4d\x18\4\0\0\0" + zeros),
            ("zstd_dictionary", "a zstd frame needs a dictionary",
             frame(zeros, b"\x01\x18\x05")),
            ("zstd_window", "a zstd frame has a window of more than 2^27 "
             "bytes", frame(zeros, b"\x00\x89")),
            ("zstd_content_size", "the content size of a zstd frame is not "
             "decoded_size", frame(zeros, b"\x80\x18\5\0\0\0")),
            ("zstd_length", "a zstd frame decodes to fewer bytes than "
             "decoded_size", frame(zeros[:3], b"\x00\x18"))):
        invalid(name, "D5.2", what, coded(m, {data_block(m, 1): one_block(
            stored, 4)}))

    # -- the directory
    def entry(name, section, what, *sets, model=None):
        q = Patch(model or small())
        for table, at, fmt, v in sets:
            q.entry(table, at, fmt, v)
        invalid(name, section, what, q)
    q = Patch(small())
    entry("table_repeated", "D6.1", "two table entries have the same id",
          (ARRAY, 0, "H", BLOCK))
    entry("table_not_aligned", "D6.1", "a table does not begin at a multiple of "
          "8", (LEVEL, 16, "Q", q.tables[LEVEL][3] - q.dir + 4),
          (LEVEL, 8, "Q", 1))
    entry("table_outside", "D6.1", "a table ends after the end of the "
          "directory", (LEVEL, 16, "Q", 1 << 40))
    entry("table_size_overflow", "D6.1", "the size of a table does not fit in "
          "64 bits", (LEVEL, 8, "Q", 1 << 61))
    entry("tables_overlap", "D6.1", "two tables overlap",
          (LEVEL, 16, "Q", q.tables[HIERARCHY][3] - q.dir))
    entry("record_too_small", "D6.1", "the records of a table are too short, "
          "although there are none", (LEVEL, 4, "I", 0), model=base())
    entry("record_size_odd", "D6.1", "the record size of a table is not a "
          "multiple of 8", (LEVEL, 4, "I", 12), model=base())
    q = Patch(base())
    q.entry(ATTR, 2, "H", 0)
    invalid("table_not_critical", "D6.2", "a known table does not have the "
            "critical bit", q)
    q = Patch(base(attributes=[]))
    q.entry(ATTR, 0, "H", 12).entry(ATTR, 2, "H", 0)
    invalid("table_absent", "D6.2", "there is no table ATTR", q)
    q = Patch(small())
    invalid("too_few_names", "D6.3", "NAMES has one name less than there are "
            "records", q.entry(NAMES, 8, "Q", q.tables[NAMES][2] - 7))
    q = Patch(small())
    q.raw(q.tables[NAMES][3] + 2, b"\0")
    invalid("too_many_names", "D6.3", "NAMES has one name more than there are "
            "records", q)
    q = Patch(small())
    invalid("last_name_not_ended", "D6.3", "the last name has no zero byte "
            "after it", q.entry(NAMES, 8, "Q", q.tables[NAMES][2] - 1))


def make_unsupported():
    def patched(name, what, table, i, at, fmt, v, model=None):
        unsupported(name, what, Patch(model or small()).set(table, i, at, fmt,
                                                            v))
    good = bytes(Patch(small()).buf)
    major, minor = mx.VERSION
    unsupported("major_version", "the next major version", stamped(
        good[:9] + bytes([major + 1, 0]) + good[11:]))
    unsupported("minor_version", "the next minor version of major version 0",
                stamped(good[:10] + bytes([minor + 1]) + good[11:]))
    unsupported("older_version", "version 0.2",
                stamped(good[:9] + b"\0\2" + good[11:]))
    patched("codec", "codec 2", BLOCK, 0, 28, "B", 2)
    patched("filter", "filter 3", BLOCK, 0, 29, "B", 3)
    patched("array_type", "physical type 14", ARRAY, 2, 0, "B", 14)
    patched("logical_type", "logical type 5", ARRAY, 2, 1, "B", 5)
    patched("array_flag", "bit 1 of the flags of an array", ARRAY, 2, 2, "H",
            2)
    patched("field_owner", "a field with owner code 9", FIELD, -1, 0, "B", 9)
    patched("attribute_owner", "an attribute with owner code 9", ATTR, -1, 0,
            "B", 9)
    patched("elem_type", "a matrix with element type 14", MATRIX, 0, 48, "B",
            14)
    patched("tree_flag", "bit 31 of the flags of a tree", TREE, 0, 4, "I",
            1 << 31)
    patched("attribute_flag", "bit 1 of the flags of an attribute", ATTR, 0, 1,
            "B", 3)
    unsupported("table_flag", "bit 1 of the flags of a table entry",
                Patch(small()).entry(ATTR, 2, "H", 3))
    p = Patch(base())
    d = bytes(p.buf[p.dir:p.dir + p.dir_size])
    d = struct.pack("<II", 12, 0) + b"".join(
        struct.pack("<HHIQQ", t, 1, s, n, off - p.dir + 24)
        for t, (_, s, n, off) in p.tables.items()) + struct.pack(
        "<HHIQQ", 12, 1, 8, 0, 24 + len(d)) + d[8 + 24 * 11:]
    out = bytes(p.buf[:p.dir]) + d + bytes(-len(d) % 8)
    out += struct.pack("<QQQIBBBB", p.dir, len(d), len(d), zlib.crc32(d), 0, 0,
                       1, 0)
    out += struct.pack("<Q", len(out) + 48) + mx.END_MAGIC + bytes(32)
    unsupported("critical_table", "an unknown table with the critical bit",
                stamped(out))
    for name, table, i, at in (("array_type_0", ARRAY, 2, 0),
                               ("elem_type_0", MATRIX, 0, 48)):
        invalid(name, "D1", "code 0, which is never valid here",
                Patch(small()).set(table, i, at, "B", 0))


def make_array_errors():
    """Sections D2 and D7. Array 1 belongs to the first field."""
    def go(name, section, what, values, *sets, n=3):
        p = Patch(base(n, fields=[field("a", values)]))
        for at, fmt, v in sets:
            p.set(ARRAY, 1, at, fmt, v)
        invalid(name, section, what, p)

    def bytes_(name, section, what, values, at, data, which=8, n=3):
        p = Patch(base(n, fields=[field("a", values)]))
        invalid(name, section, what, p.data(1, at, data, which))
    abc = text("a", "b", "c")
    i8 = ints(1, None, 3)
    full = ints(1, 2, 3)
    e = enum([0, 1, 0], ["x", "y"])
    lst = array("list", [1, 1, 1], child=ints(1, 2, 3))
    q = Patch(small())
    q.raw(q.tables[NAMES][3], b"\xff")
    invalid("name_not_utf8", "D2", "a name is not valid UTF-8", q)
    bytes_("string_not_utf8", "D2", "an element of a string array is not valid "
           "UTF-8", abc, 0, b"\xff", 12)
    bytes_("string_with_zero_byte", "D2", "an element of a string array has a "
           "zero byte", abc, 1, b"\0", 12)
    bytes_("character_across_elements", "D2", "the two bytes of a character "
           "are in two elements", text(chr(0xE9), "", ""), 8,
           struct.pack("<Q", 1))
    bytes_("bitmap_padding", "D2", "an unused bit of a validity bitmap is set",
           i8, 0, b"\x85", 4)
    bytes_("bool_padding", "D2", "an unused bit of a bool array is set",
           array("bool", [True, False, True]), 0, b"\x85")

    p = Patch(base(2, fields=[field("a", ints(1, 2)), field("b", ints(1, 2))]))
    r = copy.deepcopy(p).set(ARRAY, 2, 8, "I", p.get(ARRAY, 1, 8))
    invalid("block_used_twice", "D7.1", "two arrays use one block. Many arrays "
            "that do would make a small file decode to a very large one", r)
    r = copy.deepcopy(p).set(FIELD, 1, 8, "I", p.get(FIELD, 0, 8))
    invalid("array_used_twice", "D7.1", "two fields use one array", r)
    go("no_such_block", "D7.1", "data_block is not the number of a block", full,
       (8, "I", 1000))
    go("no_data_block", "D7.1", "data_block is NONE", full, (8, "I", NONE))
    go("ordered_without_enum", "D7.1", "the ordered flag on an array of numbers",
       full, (2, "H", 1))
    go("logical_param", "D7.1", "logical_param is 1 for an array of numbers",
       full, (20, "I", 1))

    go("string_without_text", "D7.2", "a string array has no extra_block", abc,
       (12, "I", NONE))
    p = Patch(base(3, fields=[field("a", array("int8", [1, None, 3]))]))
    p.set(ARRAY, 1, 12, "I", p.get(ARRAY, 1, 4)).set(ARRAY, 1, 4, "I", NONE)
    p.set(ARRAY, 1, 32, "Q", 0)
    invalid("extra_block_on_numbers", "D7.2", "an array of numbers has an "
            "extra_block", p)
    p = Patch(base(3, fields=[field("a", e)]))
    p.set(ARRAY, 1, 1, "B", 0)
    invalid("child_on_numbers", "D7.2", "an array of numbers has a child", p)
    go("list_without_child", "D7.2", "a list array has no child", lst,
       (16, "I", NONE))
    go("no_such_child", "D7.2", "child_array is not the number of an array", lst,
       (16, "I", 1000))
    p = Patch(base(3, fields=[field("a", lst), field("b", copy.deepcopy(
        lst))]))
    p.set(ARRAY, 1, 16, "I", 3).set(FIELD, 1, 8, "I", 2)
    invalid("list_of_lists", "D7.2", "the child of a list is a list", p)
    go("data_size", "D7.2", "the data block is too short for the length", full,
       (24, "Q", 4))
    go("data_size_overflow", "D7.2", "the size of the data does not fit in 64 "
       "bits", array("float64", [1, 2, 3]), (24, "Q", (1 << 61) + 3))
    bytes_("first_offset", "D7.2", "the first offset of a string array is not "
           "0", abc, 0, struct.pack("<Q", 1))
    bytes_("offsets_decrease", "D7.2", "the offsets of a string array decrease",
           text("aa", "b", "c"), 16, struct.pack("<Q", 1))
    bytes_("last_offset", "D7.2", "the last offset is less than the length of "
           "the text", abc, 24, struct.pack("<Q", 2))
    bytes_("offset_past_the_text", "D7.2", "an offset is greater than the "
           "length of the text", abc, 24, struct.pack("<Q", 1 << 40))
    bytes_("list_past_its_child", "D7.2", "the last offset of a list array is "
           "not the length of the child", lst, 24, struct.pack("<Q", 4))

    go("null_count", "D7.3", "null_count is not the number of clear bits", i8,
       (32, "Q", 2))
    go("null_count_without_bitmap", "D7.3", "null_count is 1 without a "
       "validity block", full, (32, "Q", 1))
    # The second field, which goes away, lends its data as the bitmap.
    p = Patch(base(3, fields=[field("a", array("int16", [1, None, 3])),
                              field("b", array("int16", [1, 2, 3]))]))
    bitmap = p.get(ARRAY, 1, 4)
    p.set(ARRAY, 1, 4, "I", p.get(ARRAY, 2, 8)).fewer(FIELD, 1)
    p.set(ARRAY, 2, 8, "I", bitmap)
    p.set(ARRAY, 2, 0, "B", 2).set(ARRAY, 2, 24, "Q", 1)
    invalid("bitmap_size", "D7.3", "a validity block has 6 bytes for 3 "
            "elements", p)
    bytes_("number_under_missing", "D7.3", "the number under a missing element "
           "is not zero", i8, 1, b"\1")
    bytes_("nan_under_missing", "D7.3", "a NaN under a missing element",
           array("float64", [1, None, 3]), 8, struct.pack("<d", math.nan))
    p = Patch(base(3, fields=[field("a", text("a", None, "c"))]))
    p.data(1, 8, struct.pack("<2Q", 1, 2))
    p.data(1, 0, struct.pack("<4Q", 0, 1, 2, 2))
    invalid("text_under_missing", "D7.3", "a missing string is not empty", p)

    bytes_("enum_code", "D7.4", "an enum code has no level", e, 0, b"\2")
    go("enum_on_int8", "D7.4", "enum codes of type int8", e, (0, "B", 2))
    invalid("enum_level_repeated", "D7.4", "two levels of an enum are the same",
            base(fields=[field("a", enum([0, 1, 0], ["x", "x"]))]))
    invalid("enum_level_missing", "D7.4", "a level of an enum is missing",
            base(fields=[field("a", enum([0, 0, 0], ["x", None]))]))
    p = Patch(base(3, fields=[field("a", e), field("b", full)]))
    p.set(ARRAY, 1, 16, "I", 3).fewer(FIELD, 1)
    invalid("enum_levels_are_numbers", "D7.4", "the levels of an enum are not "
            "strings", p)
    invalid("date_on_int64", "D7.4", "a date of type int64", base(fields=[
        field("a", array("int64", [1, 2, 3], "date"))]))
    invalid("datetime_on_int32", "D7.4", "a datetime of type int32",
            base(fields=[field("a", array("int32", [1, 2, 3], "datetime"))]))
    invalid("ref_on_uint64", "D7.4", "a ref of type uint64", base(fields=[
        field("a", array("uint64", [0, 1, 2], "ref", axis=0))]))
    invalid("ref_value", "D7.4", "a ref is not less than the length of the "
            "axis", base(fields=[field("a", ref([0, 1, 3], 0))]))
    invalid("ref_axis", "D7.4", "a ref points into an axis that does not exist",
            base(fields=[field("a", ref([0, 1, 2], 1))]))


def make_object_errors():
    """Sections D8 to D15."""
    def go(name, section, what, change):
        m = small()
        change(m)
        invalid(name, section, what, m)

    def rec(name, section, what, *sets, model=None):
        p = Patch(model or small())
        for table, i, at, fmt, v in sets:
            p.set(table, i, at, fmt, v)
        invalid(name, section, what, p)

    def put(part, i, key, value):
        return lambda m: m[part][i].__setitem__(key, value)

    # -- axes
    p = Patch(base())
    invalid("no_axis", "D8.1", "there is no axis", p.fewer(AXIS, 0))
    invalid("samples_are_features", "D8.1", "the feature flag of axis 0, the "
            "sample axis, is set", {**base(), "axes": [axis("asv", 2)]})
    rec("axis_flag", "D8.1", "bit 1 of the flags of an axis",
        (AXIS, 1, 0, "B", 1 | 2))
    rec("axis_flag_7", "D8.1", "bit 7 of the flags of an axis",
        (AXIS, 1, 0, "B", 1 << 7))
    go("axis_name_empty", "D8.1", "the name of an axis is empty",
       put("axes", 1, "name", ""))
    go("axis_name_repeated", "D8.1", "two axes have the same name",
       put("axes", 1, "name", "sample"))
    for name, what, ids in (("id_repeated", "two identifiers are the same",
                             ["a", "b", "a"]),
                            ("id_empty", "an identifier is empty",
                             ["a", "", "c"]),
                            ("id_missing", "an identifier is missing",
                             ["a", None, "c"])):
        m = base()
        m["axes"][0]["ids"] = ids
        invalid(name, "D8.1", what, m)
    rec("axis_length", "D8.1", "the length of an axis is not the number of its "
        "identifiers", (AXIS, 0, 8, "Q", 4), model=base())
    p = Patch(base())
    p.set(AXIS, 0, 8, "Q", 2**32 - 1).set(ARRAY, 0, 24, "Q", 2**32 - 1)
    b = p.get(ARRAY, 0, 8)
    p.set(BLOCK, b, 16, "Q", 8 << 32).set(BLOCK, b, 28, "B", 1)
    invalid("axis_too_long", "D8.1", "an axis with 2^32 - 1 entries, one more "
            "than there are numbers for", p)

    # -- fields
    i3 = ints(1, 2, 3)
    invalid("field_of_the_file", "D9.2", "a field that belongs to the file",
            base(fields=[field("a", i3, "file")]))
    rec("field_owner_range", "D9.2", "a field of an axis that does not exist",
        (FIELD, 0, 4, "I", 1), model=base(fields=[field("a", i3)]))
    rec("history_owner", "D9.2", "a field of the history whose owner is not 0",
        (FIELD, 0, 4, "I", 1),
        model=base(fields=[field("a", i3, "history")]))
    invalid("fields_not_sorted", "D9.3", "a field of the history comes before "
            "one of an axis", base(fields=[field("a", i3, "history"),
                                           field("b", ints(1, 2, 3))]))
    invalid("field_name_empty", "D9.3", "the name of a field is empty",
            base(fields=[field("", i3)]))
    invalid("field_name_repeated", "D9.3", "two fields of one axis have the "
            "same name", base(fields=[field("a", i3), field("a", ints(
                1, 2, 3))]))
    invalid("field_length", "D9.3", "a field has 2 values for 3 entries",
            base(fields=[field("a", ints(1, 2))]))
    invalid("history_lengths", "D9.3", "two fields of the history have "
            "different lengths", base(fields=[
                field("a", i3, "history"), field("b", ints(1), "history")]))
    rec("no_such_array", "D9.1", "a field refers to an array that does not "
        "exist", (FIELD, 0, 8, "I", 1000), model=base(fields=[field("a",
                                                                    i3)]))
    hole = ints(1, None, None)
    invalid("reason_not_enum", "D9.4", "the reasons for missing values are "
            "strings", base(fields=[field("a", hole, reason=text(
                None, "r", None))]))
    invalid("reason_length", "D9.4", "there are 2 reasons for 3 values",
            base(fields=[field("a", hole, reason=enum([None, 0], ["r"]))]))
    invalid("reason_for_a_value", "D9.4", "there is a reason for a value that "
            "is not missing", base(fields=[field("a", hole, reason=enum(
                [0, 0, None], ["r"]))]))

    # -- matrices
    def matrix(name, section, what, change=(), chunk=(), model=None,
               **make):
        make = {"layout": "sparse", **make}
        m = model or base()
        if not model:
            m["axes"].append(axis("asv", 4))
        x = mx.make_matrix("m", 0, 1 if len(m["axes"]) > 1 else 0,
                           make.pop("cells", [[1, 0, 0, 2], [0] * 4,
                                              [0, 3, 0, 4]]),
                           "int8", **make)
        x.update(change)
        if x["chunks"]:
            x["chunks"][0].update(chunk)
        m["matrices"] = [x]
        invalid(name, section, what, m)

    def u32(*v):
        return array("uint32", v)
    matrix("matrix_name_empty", "D10.1", "the name of a matrix is empty",
           {"name": ""})
    go("matrix_name_repeated", "D10.1", "two matrices have the same name",
       put("matrices", 1, "name", "counts"))
    matrix("matrix_axis_range", "D10.1", "row_axis is not the number of an "
           "axis", {"row_axis": 7})
    matrix("matrix_shape", "D10.1", "a matrix without a map has fewer rows than "
           "the axis has entries", cells=[[1, 0, 0, 2]])
    matrix("map_length", "D10.1", "a map has 2 values for 3 rows",
           {"row_map": u32(0, 1)})
    matrix("map_repeated", "D10.1", "a map names an entry twice",
           {"row_map": u32(0, 1, 1)})
    matrix("map_range", "D10.1", "a map names an entry that the axis does not "
           "have", {"row_map": u32(0, 1, 3)})
    matrix("map_missing", "D10.1", "a value of a map is missing",
           {"row_map": u32(0, 1, None)})
    matrix("map_on_uint64", "D10.1", "a map of type uint64",
           {"row_map": array("uint64", [0, 1, 2])})
    rec("elem_type_string", "D10.1", "the element type of a matrix is string",
        (MATRIX, 0, 48, "B", 12))
    rec("matrix_flag", "D10.1", "bit 3 of the flags of a matrix",
        (MATRIX, 0, 49, "B", 1 | 8))
    rec("matrix_flag_7", "D10.1", "bit 7 of the flags of a matrix",
        (MATRIX, 0, 49, "B", 1 | 1 << 7))
    matrix("dense_implicit_missing", "D10.1", "a dense matrix with the flag for "
           "implicit missing", {"implicit_missing": True}, layout="dense")
    rec("n_stored", "D10.1", "n_stored is not the number of stored entries",
        (MATRIX, 0, 32, "Q", 5))
    rec("first_chunk", "D10.1", "first_chunk does not follow the chunks of the "
        "matrix before", (MATRIX, 1, 40, "I", 0))
    m = base()
    m["axes"].append(axis("asv", 3))
    matrix("symmetric_over_two_axes", "D10.1", "a symmetric matrix over two "
           "axes", cells=[[1, 0, 0], [0, 1, 0], [0, 0, 1]], symmetric=True,
           model=m)
    # The writer makes the two maps one array when it knows of the flag.
    m = base()
    m["matrices"] = [mx.make_matrix(
        "m", 0, 0, [[1, 0], [0, 1]], "int8", layout="sparse",
        row_map=u32(0, 1), col_map=u32(0, 1))]
    invalid("symmetric_maps", "D10.1", "the two maps of a symmetric matrix are "
            "not the same array, though they are equal",
            Patch(m).set(MATRIX, 0, 49, "B", 1 | 4))
    m = base()
    x = mx.make_matrix("m", 0, 0, [[1] * 3] * 3, "int8")
    m["matrices"] = [x, {**x, "name": "n"}]
    invalid("chunk_without_matrix", "D10.1", "the last CHUNK record belongs to "
            "no matrix", Patch(m).fewer(MATRIX, 1))

    # Neither this writer nor any model has a sparse matrix with a bitmap. It
    # changes places with the array of a field, which has one.
    def bitmap(name, what, implicit_missing, nothing_missing=False):
        m = base(4, fields=[field("a", ints(1, None, 3, 4))])
        m["matrices"] = [mx.make_matrix(
            "m", 0, 0, [[1, 2, None, None], [3, 4, None, None], [None] * 4,
                        [None] * 4], "int8", layout="sparse",
            implicit_missing=implicit_missing)]
        if not implicit_missing:
            m["matrices"] = [mx.make_matrix(
                "m", 0, 0, [[1, 2, 0, 0], [3, 4, 0, 0], [0] * 4, [0] * 4],
                "int8", layout="sparse")]
        p = Patch(m)
        v, a = p.get(CHUNK, 0, 16), p.get(FIELD, 0, 8)
        p.set(CHUNK, 0, 16, "I", a).set(FIELD, 0, 8, "I", v)
        if nothing_missing:
            p.data(a, 0, b"\x0f", which=4).set(ARRAY, a, 32, "Q", 0)
        invalid(name, "D10.2", what, p)
    bitmap("sparse_bitmap", "the values of a sparse matrix have a validity "
           "bitmap", False)
    bitmap("sparse_bitmap_full", "the values of a sparse matrix have a "
           "validity bitmap, in which nothing is missing", False, True)
    bitmap("implicit_missing_bitmap", "the values of a sparse matrix of "
           "implicit missing have a validity bitmap", True)
    m = base()
    x = mx.make_matrix("m", 0, 0, [[1, 0, 0], [0, 1, 0], [0, 0, 1]], "int8",
                       layout="sparse", symmetric=True)
    x["chunks"][0]["indices"] = [1, 1, 2]
    m["matrices"] = [x]
    invalid("above_the_diagonal", "D10.2", "a symmetric matrix stores a cell "
            "above the diagonal", m)

    rec("chunk_row_start", "D10.3", "the first chunk does not begin at row 0",
        (CHUNK, 0, 0, "Q", 1))
    matrix("chunks_do_not_cover", "D10.3", "a matrix with rows has no chunks",
           {"chunks": []})
    matrix("chunk_without_rows", "D10.3", "a chunk has no rows",
           chunk={"row_count": 0}, max_entries=1)
    matrix("chunk_past_the_end", "D10.3", "a chunk has more rows than the "
           "matrix", chunk={"row_count": 4, "offsets": [0, 2, 2, 4, 4]})
    rec("values_type", "D10.3", "the values are not of the type of the matrix",
        (MATRIX, 0, 48, "B", 2))
    matrix("sparse_without_values", "D10.3", "a sparse matrix of numbers has no "
           "values", chunk={"values": None})
    matrix("sparse_without_indices", "D10.3", "a sparse matrix has no column "
           "numbers", chunk={"indices": None})
    matrix("dense_with_offsets", "D10.3", "a chunk of a dense matrix has "
           "offsets", layout="dense", chunk={"offsets": [0, 1]})
    matrix("dense_length", "D10.3", "a dense matrix has one value too few",
           layout="dense", chunk={"values": [1] * 11})
    m = base()
    m["axes"].append(axis("asv", 4))
    m["matrices"] = [mx.make_matrix("m", 0, 1, [[1, 0, 0, 2], [0] * 4,
                                                [0, 3, 0, 4]], "int8",
                                    layout="sparse")]
    p = Patch(m)
    v = p.get(CHUNK, 0, 16)
    b = p.get(ARRAY, v, 8)
    p.set(ARRAY, v, 24, "Q", 3).set(BLOCK, b, 8, "Q", 3)
    p.set(BLOCK, b, 16, "Q", 3).raw(p.get(BLOCK, b, 0, "Q") + 3, b"\0")
    invalid("values_length", "D10.3", "there are more column numbers than "
            "values", p)
    matrix("offsets_length", "D10.3", "offsets_array has not one element more "
           "than there are rows", chunk={"offsets": [0, 2, 4]})
    matrix("offsets_first", "D10.3", "the first offset of a chunk is not 0",
           chunk={"offsets": [1, 2, 2, 4]})
    matrix("offsets_fall", "D10.3", "the offsets of a chunk decrease",
           chunk={"offsets": [0, 3, 2, 4]})
    matrix("offsets_last", "D10.3", "the last offset of a chunk is not the "
           "number of its entries", chunk={"offsets": [0, 2, 2, 3]})
    p = Patch(m)
    p.set(ARRAY, p.get(CHUNK, 0, 20), 0, "B", 4)
    invalid("indices_type", "D10.3", "column numbers of type int32", p)
    matrix("columns_not_increasing", "D10.3", "the column numbers of a row "
           "decrease", chunk={"indices": [3, 0, 1, 3]})
    matrix("column_repeated", "D10.3", "a row stores a cell twice",
           chunk={"indices": [0, 0, 1, 3]})
    matrix("column_range", "D10.3", "a column number is not less than n_cols",
           chunk={"indices": [0, 4, 1, 3]})

    # -- trees
    def treed(name, section, what, up, ax=0, title="t", **data):
        m = base()
        t = tree(title, ax, up)
        t.update(data)
        m["trees"] = [t]
        invalid(name, section, what, m)
    good = [3, 3, 3, None]
    f64 = "float64"
    treed("tree_name_empty", "D11.1", "the name of a tree is empty", good,
          title="")
    m = base(trees=[tree("t", 0, good), tree("t", 0, good)])
    invalid("tree_name_repeated", "D11.1", "two trees over one axis have the "
            "same name", m)
    treed("tree_axis_range", "D11.1", "a tree over an axis that does not exist",
          good, ax=5)
    treed("tree_too_few_nodes", "D11.2", "a tree has fewer nodes than the axis "
          "has entries", [None, None])
    treed("parent_is_a_tip", "D11.2", "the parent of a node is a tip",
          [3, 2, 3, None])
    treed("parent_range", "D11.2", "a parent is not the number of a node",
          [3, 3, 9, None])
    treed("parent_is_itself", "D11.2", "a node is its own parent",
          [3, 3, 3, 3, None])
    treed("parent_comes_first", "D11.2", "a parent has a smaller number than "
          "its child", [3, 3, 4, 4, 3, None])
    treed("two_roots", "D11.2", "two internal nodes have no parent",
          [3, 3, 4, None, None])
    treed("node_without_children", "D11.2", "an internal node has no children",
          [4, 4, 4, 4, None])
    treed("parent_missing", "D11.2", "an element of parent_array is missing",
          good, parent=u32(3, 3, None, NONE))
    treed("parent_on_uint64", "D11.2", "parents of type uint64", good,
          parent=array("uint64", [3, 3, 3, NONE]))
    treed("length_on_float32", "D11.3", "branch lengths of type float32", good,
          length=array("float32", [1, 1, 1, None]))
    treed("length_length", "D11.3", "there is one branch length too few", good,
          length=array(f64, [1, 1, 1]))
    treed("length_of_absent_tip", "D11.3", "a tip that is not in the tree has a "
          "branch length", [3, 3, None, None], length=array(
              f64, [1, 1, 1, None]))
    treed("label_length", "D11.3", "there are more labels than internal nodes",
          good, label=text("a", "b"))
    treed("support_on_float32", "D11.3", "support values of type float32", good,
          support=array("float32", [1]))

    # -- hierarchies
    def ranked(name, what, *levels, title="h", ax=0):
        m = base(fields=[
            field("a", text("x", None, "y")), field("n", ints(1, 2, 3)),
            field("e", text("x", "", None)),
            field("d", array("int32", [1, 2, 3], "date")),
            field("o", text("x", "y"), owner=1)])
        m["axes"].append(axis("asv", 2))
        m["hierarchies"] = [hierarchy(title, ax, *levels)]
        invalid(name, "D12", what, m)
    ranked("hierarchy_name_empty", "the name of a hierarchy is empty",
           (0, None), title="")
    ranked("hierarchy_axis_range", "a hierarchy over an axis that does not "
           "exist", (0, None), ax=9)
    ranked("no_levels", "a hierarchy has no levels")
    ranked("level_is_a_number", "a level is a field of numbers", (1, None))
    ranked("level_repeated", "a field is two levels of one hierarchy",
           (0, None), (0, None))
    ranked("level_of_another_axis", "a level is a field of another axis",
           (4, None))
    ranked("level_range", "a level is not the number of a field", (77, None))
    ranked("level_empty_text", "an unassigned level is an empty text and not a "
           "missing value", (2, None))
    ranked("confidence_is_text", "the confidence of a level is text", (0, 0))
    ranked("confidence_is_a_date", "the confidence of a level is a date",
           (0, 3))
    m = base(1, fields=[field("a", text("x"))])
    m["hierarchies"] = [hierarchy(n, 0, (0, None)) for n in ("h", "i")]
    invalid("level_without_hierarchy", "D12", "the last LEVEL record belongs to "
            "no hierarchy, and refers to no field", Patch(m).fewer(
                HIERARCHY, 1).set(LEVEL, 1, 0, "I", 0x7FFFFFF0))
    invalid("first_level", "D12", "first_level does not follow the levels of "
            "the hierarchy before", Patch(m).set(HIERARCHY, 1, 4, "I", 0))
    m["hierarchies"][1]["name"] = "h"
    invalid("hierarchy_name_repeated", "D12", "two hierarchies over one axis "
            "have the same name", m)

    # -- attributes
    def attributed(name, section, what, *more, first=()):
        invalid(name, section, what, base(attributes=[
            *first, *identity(), *more]))
    one = ints(1)
    attributed("key_empty", "D13", "the key of an attribute is empty",
               first=[attr("", one)])
    attributed("key_control", "D13", "the key of an attribute has a tab",
               attr("lab\tx", one))
    attributed("key_delete", "D13", "the key of an attribute has the control "
               "character U+007F", attr("lab\x7f", one))
    p = Patch(base(1, attributes=[*identity(), attr("lab:x", one)]))
    p.raw(p.tables[NAMES][3] + p.tables[NAMES][2] - 2, b"\xff")
    invalid("key_not_utf8", "D2", "the key of an attribute is not valid UTF-8",
            p)
    attributed("key_repeated", "D13", "an owner has two attributes with one "
               "key", attr("lab:x", one), attr("lab:x", ints(1)))
    attributed("attributes_not_sorted", "D13", "the attributes are not sorted "
               "by key", attr("lab:y", one), attr("lab:x", ints(1)))
    attributed("scalar_length", "D13", "a single value has two elements",
               attr("lab:x", ints(1, 2)))
    attributed("attribute_owner_range", "D13", "an attribute of a tree that "
               "does not exist", attr("lab:x", one, "tree"))
    attributed("attribute_file_owner", "D13", "an attribute of the file whose "
               "owner is not 0", attr("lab:x", one, "file", 1))
    attributed("attribute_of_history", "D9.2", "an attribute that belongs to "
               "the history", attr("lab:x", one, "history"))

    writer, written = identity()
    for name, what, attributes in (
            ("no_file_written", "there is no `file_written`", [writer]),
            ("no_file_writer", "there is no `file_writer`", [written]),
            ("file_writer_empty", "`file_writer` is empty",
             [attr("file_writer", text("")), written]),
            ("file_writer_missing", "`file_writer` is a missing value",
             [attr("file_writer", text(None)), written]),
            ("file_written_is_a_date", "`file_written` is a date and not a "
             "datetime", [writer, attr("file_written", array("int32", [1],
                                                             "date"))]),
            ("file_written_sequence", "`file_written` is a sequence",
             [writer, {**written, "scalar": False}]),
            ("identifier_empty", "`identifier` is empty",
             [writer, written, attr("identifier", text(""))]),
            ("default_absent", "`default` names a matrix that does not exist",
             [attr("default", text("x")), writer, written]),
            ("default_is_a_number", "`default` is not a string",
             [attr("default", one), writer, written])):
        section = "D13.1" if "_is_a_" in name or "sequence" in name else \
            "D15.5" if name.startswith("identifier") else \
            "D15.2" if name.startswith("default") else "D15.1"
        invalid(name, section, what, base(attributes=attributes))

    # A registered column of the history of another type.
    for name, what, column, values in (
            ("time_is_a_date", "is a date", "time",
             array("int32", [1, 2], "date")),
            ("time_is_a_number", "is an integer without a logical type",
             "time", array("int64", [1, 2])),
            ("tool_is_an_enum", "is an enum", "tool",
             enum([0, 0], ["a"])),
            ("version_is_a_number", "is a number", "version",
             array("float64", [1.5, 2])),
            ("action_is_a_list", "is a list of strings", "action",
             array("list", [1, 0], child=text("a"))),
            ("parameters_missing_are_bools", "is a bool, of which every value "
             "is missing", "parameters", array("bool", [None, None])),
            ("citations_are_strings", "is a string and not a list",
             "citations", text("a", "b")),
            ("citations_are_enums", "is a list of enums", "citations",
             array("list", [1, 1], child=enum([0, 0], ["a"]))),
            ("inputs_are_numbers", "is a list of integers", "inputs",
             array("list", [1, 1], child=ints(1, 2))),
            ("environment_is_a_list", "is a list of strings", "environment",
             array("list", [1, 1], child=text("a", "b"))),
            ("duration_is_text", "is a string", "duration", text("1", "2")),
            ("duration_is_a_datetime", "is a datetime", "duration",
             array("int64", [1, 2], "datetime"))):
        invalid("history_" + name, "D14", "the column `%s` of the history %s"
                % (column, what), base(fields=[field(column, values,
                                                     "history")]))

    # A registered key of another type, on each kind of owner. small() has two
    # attributes of the file and one of each kind of object.
    number, two = ints(1), text("a", "b")
    for name, what, t in (
            ("title_is_a_number", "`title` of the file is a number",
             attr("title", number)),
            ("title_is_a_sequence", "`title` of the file is a sequence of one "
             "string", attr("title", text("a"), scalar=False)),
            ("title_is_an_enum", "`title` of the file is an enum",
             attr("title", enum([0], ["a"]))),
            ("title_missing_is_a_bool", "`title` of the file is a bool whose "
             "value is missing", attr("title", array("bool", [None]))),
            ("data_owner_is_one_string", "`data_owner` of the file is one "
             "string and not a sequence", attr("data_owner", text("a"))),
            ("file_author_is_numbers", "`file_author` of the file is a "
             "sequence of numbers", attr("file_author", ints(1, 2),
                                         scalar=False)),
            ("lib_layout_is_a_bool", "`lib_layout` of an axis is a bool",
             attr("lib_layout", array("bool", [True]), "axis", 1)),
            ("computed_from_is_one_string", "`computed_from` of an axis is "
             "one string and not a sequence",
             attr("computed_from", text("counts"), "axis", 0)),
            ("unit_is_a_number", "`unit` of a field of an axis is a number",
             attr("unit", number, "field", 1)),
            ("unit_is_a_list", "`unit` of a field of the rows of a matrix is "
             "a list of strings", attr("unit", array(
                 "list", [2], child=two), "field", 5)),
            ("tz_is_a_sequence", "`tz` of a field of the history is a "
             "sequence", attr("tz", two, "field", 6, scalar=False)),
            ("depth_is_text", "`depth` of a matrix is a string",
             attr("depth", text("1000"), "matrix", 0)),
            ("depth_is_a_bool", "`depth` of a matrix is a bool",
             attr("depth", array("bool", [True]), "matrix", 0)),
            ("depth_is_a_date", "`depth` of a matrix is a date",
             attr("depth", array("int32", [1], "date"), "matrix", 1)),
            ("depth_is_a_sequence", "`depth` of a matrix is a sequence of one "
             "number", attr("depth", number, "matrix", 1, scalar=False)),
            ("run_date_is_text", "the attribute `run_date` of a matrix is a "
             "string", attr("run_date", text("2025-12-23"), "matrix", 1)),
            ("run_date_is_a_plain_number", "the attribute `run_date` of a "
             "matrix is an integer", attr("run_date", number, "matrix", 1)),
            ("method_is_a_ref", "`method` of a tree is a ref",
             attr("method", ref([0], 0), "tree")),
            ("database_version_is_a_number", "`version` of a hierarchy is a "
             "number", attr("version", array("float64", [138.1]),
                            "hierarchy"))):
        m = small()
        same = [i for i, a in enumerate(m["attributes"])
                if (a["owner_type"], a["owner"], a["key"]) ==
                (t["owner_type"], t["owner"], t["key"])]
        for i in same:
            del m["attributes"][i]
        m["attributes"].append(t)
        m["attributes"].sort(key=lambda a: (
            mx.OWNER_CODES[a["owner_type"]], a["owner"], a["key"]))
        invalid("type_of_" + name, "D13.1", what, m)
    m = base(2, fields=[field("run_date", ints(1, 2), "matrix_rows")])
    m["matrices"] = [mx.make_matrix("m", 0, 0, [[1, 2], [3, 4]], "int8")]
    invalid("run_date_is_a_number", "D15.4", "the field `run_date` of the rows "
            "of a matrix is neither a date nor a datetime", copy.deepcopy(m))
    m["fields"][0]["values"] = array("int32", [1, 2], "date")
    m["attributes"].append(attr("run_date", array("int32", [None], "date"),
                                "matrix"))
    invalid("run_date_twice", "D15.4", "a matrix has `run_date` as a field and "
            "as an attribute, whose value is missing", m)


# ---------------------------------------------------------------------------
# Output
# ---------------------------------------------------------------------------

def make_key_errors():
    """The rules of section D15.3 for structural keys."""
    def go(name, what, change):
        """subject_key and time_key come after the two attributes that every
        file has."""
        m = related()
        change(m, m["attributes"], {(f["owner"], f["name"]): f
                                    for f in m["fields"]})
        invalid(name, "D13.1" if "key_is_a_" in name else "D15.3", what, m)

    def holds(owner, name, values):
        def change(m, attributes, fields):
            fields[owner, name]["values"] = values
        return change
    go("key_of_no_field", "`time_key` of the file names a field that no axis "
       "has", lambda m, a, f: a.__setitem__(3, attr("time_key", text("day"))))
    go("key_of_a_field_elsewhere", "`time_key` of an axis names a field that "
       "only another axis has", lambda m, a, f: a.append(
           attr("time_key", text("date"), "axis", 1)))
    go("subject_is_a_number", "the field of `subject_key` is an integer",
       holds(0, "subject", ints(1, 1, 2, 2)))
    go("subject_is_a_date", "the field of `subject_key` is a date",
       holds(0, "subject", array("int32", [1, 1, 2, 2], "date")))
    go("time_is_text", "the field of `time_key` is a string",
       holds(2, "date", text(*"abc")))

    def batch(values, name="run"):
        def change(m, attributes, fields):
            m["fields"].insert(0, field("run", values))
            attributes.insert(0, attr("batch_key", text(name)))
        return change
    go("batch_of_no_field", "`batch_key` of the file names a field that no "
       "axis has", batch(text(*"aabb"), "plate"))
    go("batch_is_a_number", "the field of `batch_key` is an integer",
       batch(ints(1, 1, 2, 2)))
    go("batch_is_a_date", "the field of `batch_key` is a date",
       batch(array("int32", [1, 1, 2, 2], "date")))

    def change_key(**parts):
        def change(m, attributes, fields):
            attributes[2] = {**attributes[2], **parts}
        return change
    go("key_is_a_sequence", "`subject_key` is a sequence of one string",
       change_key(scalar=False))
    go("key_is_a_number", "`subject_key` is a number",
       change_key(value=ints(1)))


    def no_key(value, owner):
        def change(m, attributes, fields):
            fields[2, "subject"]["values"] = ints(1, 2, None)
            attributes.append(attr("subject_key", value, "axis", owner))
        return change
    go("no_key_elsewhere", "an axis says with a missing value that it has no "
       "`subject_key`, and the field of another, for which that of the file "
       "holds, is a number", no_key(text(None), 0))
    go("no_key_is_a_number", "`subject_key` of an axis is a number whose "
       "value is missing", no_key(ints(None), 2))


def build():
    """All files as {path: bytes}. Checks that moxiref says of each what the
    manifest says."""
    del FILES[:]
    make_valid()
    make_frame_errors()
    make_unsupported()
    make_array_errors()
    make_object_errors()
    make_key_errors()
    out, lines, bad = {}, ["file\tresult\tsection\tshows"], []
    for name, result, section, what, data in FILES:
        path = name + ".moxi"
        if path in out:
            bad.append("%s: the name occurs twice" % name)
        out[path] = data
        assert "\t" not in what and "\n" not in what
        lines.append("\t".join((path, result, section, what)))
        try:
            model, got = mx.loads(data), "valid"
            out[name + ".json"] = mx.to_json(model).encode("utf-8")
        except mx.MoxiUnsupported as e:
            got, why = "unsupported", e
        except mx.MoxiLimit as e:
            got, why = "too large", e
        except mx.MoxiError as e:
            got, why = "invalid", e
        if got != result:
            bad.append("%s: %s, not %s" % (name, got, result))
        elif got != "valid" and why.section != section:
            bad.append("%s: %s, not section %s" % (name, why, section))
    if bad:
        sys.exit("\n".join(bad))
    out["manifest.tsv"] = ("\n".join(lines) + "\n").encode("utf-8")
    return out


def existing():
    found = {}
    for part in ("valid", "invalid"):
        for name in sorted(os.listdir(os.path.join(TARGET, part))):
            with open(os.path.join(TARGET, part, name), "rb") as f:
                found[part + "/" + name] = f.read()
    with open(os.path.join(TARGET, "manifest.tsv"), "rb") as f:
        found["manifest.tsv"] = f.read()
    return found


def main():
    files = build()
    if sys.argv[1:] == ["--check"]:
        old = existing()
        wrong = sorted(k for k in files.keys() | old.keys()
                       if files.get(k) != old.get(k))
        if wrong:
            sys.exit("out of date: " + ", ".join(wrong))
    elif sys.argv[1:]:
        sys.exit(__doc__)
    else:
        for part in ("valid", "invalid"):
            folder = os.path.join(TARGET, part)
            shutil.rmtree(folder, ignore_errors=True)
            os.makedirs(folder)
        for path, data in files.items():
            with open(os.path.join(TARGET, path), "wb") as f:
                f.write(data)
    print("%d files, %d bytes" % (len(FILES), sum(map(len, files.values()))))


if __name__ == "__main__":
    main()
