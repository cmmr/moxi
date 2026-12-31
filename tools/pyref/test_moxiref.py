"""Tests for moxiref.py. Run with: python -m unittest test_moxiref (from this
directory) or python tools/pyref/test_moxiref.py."""

import copy
import hashlib
import json
import math
import os
import random
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import make_corpus                                              # noqa: E402
import moxiref as mx                                            # noqa: E402
from moxiref import MoxiError, MoxiLimit, MoxiUnsupported, array  # noqa: E402

NONE = 0xFFFFFFFF
NAMES, BLOCK, ARRAY, AXIS, FIELD, MATRIX, CHUNK, TREE, HIERARCHY, LEVEL, \
    ATTR = range(1, 12)

E_ACUTE = chr(0xE9)                 # two bytes in UTF-8
KANJI = chr(0x6F22) + chr(0x5B57)   # three bytes each
EMOJI = chr(0x1F9EC)                # four bytes

INT_RANGE = {
    "int8": (-2**7, 2**7 - 1), "int16": (-2**15, 2**15 - 1),
    "int32": (-2**31, 2**31 - 1), "int64": (-2**63, 2**63 - 1),
    "uint8": (0, 2**8 - 1), "uint16": (0, 2**16 - 1),
    "uint32": (0, 2**32 - 1), "uint64": (0, 2**64 - 1)}


HASH = "0123456789abcdef" * 4


def stamped(data):
    """A file with the hash that section D4.1 asks for. It shares nothing with
    moxiref."""
    data = bytes(data)[:-32]
    return data + hashlib.sha256(data).digest()


def identity():
    """The two required attributes, in the order of the ATTR table."""
    return [{"key": "file_writer", "owner_type": "file", "owner": 0,
             "scalar": True, "value": array("string", ["test 1.0"])},
            {"key": "file_written", "owner_type": "file", "owner": 0,
             "scalar": True, "value": array("int64", [10**15], "datetime")}]


def identified(model):
    """The model with fixed identity attributes, unless it has its own."""
    attributes = list(model["attributes"])
    have = {a["key"] for a in attributes if a["owner_type"] == "file"}
    for a in identity():
        if a["key"] not in have:
            at = sum(b["owner_type"] == "file" and b["key"] < a["key"]
                     for b in attributes)
            attributes.insert(at, a)
    return {**model, "attributes": attributes}


def base(n=4, **parts):
    """A model with a sample axis of n entries and nothing else."""
    m = {"version": [0, 3],
         "axes": [{"name": "samples", "feature": False,
                   "ids": ["S%d" % i for i in range(n)]}],
         "fields": [], "matrices": [], "trees": [], "hierarchies": [],
         "attributes": identity()}
    m.update(parts)
    return m


def axis(name, n, feature=True, prefix="F"):
    return {"name": name, "feature": feature,
            "ids": ["%s%d" % (prefix, i) for i in range(n)]}


def field(name, values, owner_type="axis", owner=0, reason=None):
    return {"name": name, "owner_type": owner_type, "owner": owner,
            "values": values, "reason": reason}


def attr(key, value, owner_type="file", owner=0, scalar=True):
    return {"key": key, "owner_type": owner_type, "owner": owner,
            "scalar": scalar, "value": value}


def tree(parent, ax=0, name="t", rooted=True, length=None, label=None,
         support=None):
    """In `parent`, the number of nodes stands for "no parent"."""
    return {"name": name, "axis": ax, "rooted": rooted,
            "parent": array("uint32", [NONE if p == len(parent) else p
                                       for p in parent]), "length": length,
            "label": label, "support": support}


def full_model():
    """Every kind of object in one model."""
    m = base(3)
    m["axes"] += [axis("asv", 5), axis("terms", 2, False, "GO:")]
    m["fields"] = [
        field("age", array("float64", [1.5, None, math.nan]),
              reason=array("uint8", [None, 1, None], "enum",
                           levels=["not_collected", "restricted_access"])),
        field("site", array("string", ["gut", None, E_ACUTE])),
        field("phylum", array("uint8", [0, 0, 1, None, 1], "enum",
                              levels=["Firmicutes", "Bacteroidota"]),
              owner=1),
        field("genus", array("string", ["a", "b", None, None, "c"]), owner=1),
        field("conf", array("float32", [1, 0.5, 0.25, None, 1]), owner=1),
        field("batch", array("int32", [7, 8, 9]), "matrix_rows", 0),
        field("rt", array("float64", [0, 1, 2, 3, 4]), "matrix_cols", 0),
        field("time", array("int64", [-1, 10**15], "datetime"), "history"),
        field("tool", array("string", ["x", None]), "history"),
    ]
    m["matrices"] = [
        mx.make_matrix("counts", 0, 1, [[0, 5, None, 0, 2], [0] * 5,
                                        [1, 1, 1, 1, 255]], "uint8",
                       layout="sparse", max_entries=4),
        mx.make_matrix("go", 1, 2, [[True, False]] * 5, "bool",
                       layout="sparse", omit_values=True),
        mx.make_matrix("dist", 0, 0, [[0, 1, 2], [1, 0, None], [2, None, 0]],
                       "float32", layout="dense", symmetric=True),
    ]
    m["trees"] = [tree([5, 5, 6, 7, 6, 6, 7], 1,
                       length=array("float64", [1, 1, 1, 0, 1, 1, None]),
                       label=array("string", ["n1", None]),
                       support=array("float64", [None, 1]))]
    m["hierarchies"] = [{"name": "taxonomy", "axis": 1, "levels": [
        {"field": 2, "confidence": None}, {"field": 3, "confidence": 4}]}]
    m["attributes"] = [
        attr("data_owner", array("string", ["a", "b"]), scalar=False),
        attr("mieco:n", array("int64", [None])),
        attr("title", array("string", ["t"])),
        attr("feature_type", array("string", ["asv"]), "axis", 1),
        attr("unit", array("string", ["years"]), "field", 0),
        attr("value_type", array("string", ["count"]), "matrix", 0),
        attr("x:y", array("bool", [True]), "tree", 0),
        attr("source", array("string", ["SILVA"]), "hierarchy", 0),
    ]
    return identified(m)


class Patch:
    """Edits the bytes of an uncompressed file and then repairs the CRCs, so
    that a test reaches the rule it is about. Independent of moxiref."""

    def __init__(self, model):
        self.buf = bytearray(mx.dumps(identified(model), codec="none"))
        self.trailer = len(self.buf) - 80
        self.dir, _, self.dir_size = struct.unpack_from("<QQQ", self.buf,
                                                        self.trailer)
        n, = struct.unpack_from("<I", self.buf, self.dir)
        self.tables = {}
        for i in range(n):
            e = self.dir + 8 + 24 * i
            tid, _, size, count, off = struct.unpack_from("<HHIQQ", self.buf,
                                                          e)
            self.tables[tid] = (e, size, count, self.dir + off)

    def rec(self, table, i):
        _, size, count, off = self.tables[table]
        i = range(count)[i]
        return off + i * size

    def get(self, table, i, at, fmt):
        return struct.unpack_from("<" + fmt, self.buf,
                                  self.rec(table, i) + at)[0]

    def set(self, table, i, at, fmt, value):
        struct.pack_into("<" + fmt, self.buf, self.rec(table, i) + at, value)
        return self

    def entry(self, table, at, fmt, value):
        struct.pack_into("<" + fmt, self.buf, self.tables[table][0] + at,
                         value)
        return self

    def block(self, i):
        """(offset, size) of block i in the file."""
        return self.get(BLOCK, i, 0, "Q"), self.get(BLOCK, i, 8, "Q")

    def array_block(self, i, which="data"):
        return self.block(self.get(ARRAY, i, {"validity": 4, "data": 8,
                                              "extra": 12}[which], "I"))

    def poke(self, where, at, data):
        off, size = where
        assert at + len(data) <= size
        self.buf[off + at:off + at + len(data)] = data
        return self

    def done(self, crcs=True, dir_crc=True):
        if crcs:
            for i in range(self.tables[BLOCK][2]):
                off, size = self.block(i)
                if off + size <= self.trailer:
                    self.set(BLOCK, i, 24, "I",
                             zlib.crc32(self.buf[off:off + size]))
        if dir_crc:
            d = self.buf[self.dir:self.dir + self.dir_size]
            struct.pack_into("<I", self.buf, self.trailer + 24, zlib.crc32(d))
        return stamped(self.buf)


class Base(unittest.TestCase):
    def rt(self, model):
        """Round trip with and without compression."""
        model = identified(model)
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "x.moxi")
            for codec in ("zstd", "none"):
                warnings = []
                written = mx.write(model, path, codec=codec)
                back = mx.read(path, canonical=True, warnings=warnings)
                self.assertEqual(back, written)
                json.loads(mx.to_json(back))
                with open(path, "rb") as f:
                    self.assertEqual(self.load(f.read()), model)
                del back["sha256"]
                self.assertTrue(mx._same(back, model))
        return back

    def load(self, data, **options):
        """The content of a file, after a look at its hash."""
        self.assertEqual(data, stamped(data))
        model = mx.loads(data, **options)
        self.assertEqual(model.pop("sha256"), data[-32:].hex())
        return model

    def bad(self, data, section, text="", kind=MoxiError):
        with self.assertRaises(kind) as e:
            mx.loads(data)
        self.assertEqual(e.exception.section, section, str(e.exception))
        self.assertIn(text, str(e.exception))

    def refuse(self, model, section, text=""):
        """The writer refuses the model, and the reader refuses the file that
        an unchecked writer would have made of it."""
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "x.moxi")
            with self.assertRaises(MoxiError) as e:
                mx.write(model, path)
            self.assertFalse(os.path.exists(path))
        self.assertEqual(e.exception.section, section, str(e.exception))
        self.assertIn(text, str(e.exception))
        self.bad(mx._build(model), section, text)

    def refuse_build(self, model, section, text=""):
        """The model cannot even be serialised."""
        with self.assertRaises(MoxiError) as e:
            mx.dumps(model)
        self.assertEqual(e.exception.section, section, str(e.exception))
        self.assertIn(text, str(e.exception))


class TestBytes(Base):
    def test_minimal_file_by_hand(self):
        """A file assembled here from the tables of the specification."""
        def desc(off, data):
            return struct.pack("<QQQIBBBB", off, len(data), len(data),
                               zlib.crc32(data), 0, 0, 1, 0)
        offsets = struct.pack("<3Q", 0, 1, 3)
        text = b"abc"
        when, eight = struct.pack("<q", 10**15), struct.pack("<2Q", 0, 8)
        out = bytes.fromhex("894d4f58490d0a1a0a") + b"\0\3" + bytes(5)
        out += offsets + text + bytes(5) + eight + b"test 1.0" + when
        tables = {
            1: (1, 27, b"s\0file_writer\0file_written\0"),
            2: (32, 5, desc(16, offsets) + desc(40, text) + desc(48, eight) +
                desc(64, b"test 1.0") + desc(72, when)),
            3: (40, 3,
                struct.pack("<BBHIIIIIQQ", 12, 0, 0, NONE, 0, 1, NONE, 0, 2,
                            0) +
                struct.pack("<BBHIIIIIQQ", 12, 0, 0, NONE, 2, 3, NONE, 0, 1,
                            0) +
                struct.pack("<BBHIIIIIQQ", 5, 3, 0, NONE, 4, NONE, NONE, 0, 1,
                            0)),
            4: (16, 1, struct.pack("<B3xIQ", 0, 0, 2)),
            5: (16, 0, b""), 6: (56, 0, b""), 7: (32, 0, b""),
            8: (32, 0, b""), 9: (16, 0, b""), 10: (8, 0, b""),
            11: (16, 2, struct.pack("<BB2xII4x", 0, 1, 0, 1) +
                 struct.pack("<BB2xII4x", 0, 1, 0, 2))}
        head, body, at = struct.pack("<II", 11, 0), b"", 8 + 24 * 11
        for tid, (size, count, data) in tables.items():
            head += struct.pack("<HHIQQ", tid, 1, size, count, at + len(body))
            body += data + bytes(-len(data) % 8)
        self.assertEqual(len(out), 80)
        out += head + body + desc(80, head + body)
        out += struct.pack("<Q", len(out) + 48)
        out += b"\x89MOXIEND"
        digest = hashlib.sha256(out)
        out += digest.digest()
        self.assertEqual(len(out), 80 + len(head + body) + 80)
        model = base()
        model["axes"][0].update(name="s", ids=["a", "bc"])
        self.assertEqual(self.load(out, canonical=True), model)
        self.assertEqual(mx.dumps(model, codec="none"), out)
        text = mx.loads(out)["sha256"]
        self.assertEqual(text, digest.hexdigest())
        self.assertRegex(text, "^[0-9a-f]{64}$")
        self.assertEqual(mx.file_sha256(out), text)
        # It is not the hash of the file as stored.
        self.assertNotEqual(hashlib.sha256(out).hexdigest(), text)

    def test_bitmap_bit_order(self):
        p = Patch(base(10, fields=[field("b", array(
            "bool", [True, False, False, None, False, False, False, True,
                     False, True]))]))
        off, size = p.array_block(1)
        self.assertEqual(p.buf[off:off + size], b"\x81\x02")
        off, size = p.array_block(1, "validity")
        self.assertEqual(p.buf[off:off + size], b"\xf7\x03")

    def test_filters(self):
        self.assertEqual(mx._shuffle(bytes(range(6)), 2), bytes([0, 2, 4, 1,
                                                                 3, 5]))
        v = struct.pack("<4H", 5, 3, 65535, 0)
        self.assertEqual(mx._delta(v, 2), struct.pack("<4H", 5, 65534, 65532,
                                                      1))
        rnd = random.Random(1)
        for s in (1, 2, 4, 8):
            for n in (0, 1, 2, 7, 100):
                raw = rnd.randbytes(n * s)
                self.assertEqual(mx._unshuffle(mx._shuffle(raw, s), s), raw)
                self.assertEqual(mx._undelta(mx._delta(raw, s), s), raw)

    def test_filtered_uncompressed_block(self):
        """Codec 0 with a filter: this writer never makes one."""
        vals = [3, 70000, 5, -1]
        raw = struct.pack("<4i", *vals)
        for filt, enc in ((1, mx._shuffle(raw, 4)),
                          (2, mx._shuffle(mx._delta(raw, 4), 4))):
            p = Patch(base(4, fields=[field("x", array("int32", vals))]))
            p.poke(p.array_block(1), 0, enc)
            b = p.get(ARRAY, 1, 8, "I")
            p.set(BLOCK, b, 29, "B", filt).set(BLOCK, b, 30, "B", 4)
            self.assertEqual(self.load(p.done())["fields"][0]["values"]["data"],
                             vals)

    def test_deterministic(self):
        self.assertEqual(mx.dumps(full_model()), mx.dumps(full_model()))


class TestRoundTrip(Base):
    def test_full_model(self):
        self.rt(full_model())

    def test_integers(self):
        for t, (lo, hi) in INT_RANGE.items():
            for data in ([lo, hi, 0, 1], [lo, None, hi, None], [None] * 4):
                with self.subTest(type=t, data=data):
                    self.rt(base(4, fields=[field("x", array(t, data))]))

    def test_floats(self):
        inf = math.inf
        for t, big, small in (("float32", 3.4028234663852886e38, 2.0**-149),
                              ("float64", sys.float_info.max, 5e-324)):
            for data in ([big, -big, small, -0.0], [math.nan, inf, -inf, None],
                         [None] * 4, [0.0, 1.0, -1.0, 0.1 if t == "float64"
                                      else 0.5]):
                with self.subTest(type=t, data=data):
                    back = self.rt(base(4, fields=[field("x", array(t,
                                                                    data))]))
                    got = back["fields"][0]["values"]["data"]
                    for a, b in zip(got, data):
                        if b is not None and b == 0:
                            self.assertEqual(math.copysign(1, a),
                                             math.copysign(1, b))

    def test_bool(self):
        for data in ([True, False, True, True] * 5, [None, True, False, None]
                     * 5, [None] * 20):
            self.rt(base(20, fields=[field("x", array("bool", data))]))

    def test_strings(self):
        data = ["", E_ACUTE, KANJI + EMOJI, None, 'q"\\\n\t\x01\x7f', "a" * 999]
        m = base(6, fields=[field(KANJI, array("string", data))])
        m["axes"][0]["ids"][2] = EMOJI
        m["axes"][0]["name"] = E_ACUTE
        self.rt(m)
        self.assertEqual(json.loads(mx.to_json(m))["fields"][0]["values"]
                         ["data"], data)

    def test_logical(self):
        for a in (array("int32", [-1, 0, None, 20000], "date"),
                  array("int64", [-1, 0, None, 10**17], "datetime"),
                  array("uint32", [3, 0, None, 1], "ref", axis=0),
                  array("uint32", [1, 0, None, 1], "ref", axis=1)):
            m = base(4, fields=[field("x", a)])
            m["axes"].append(axis("f", 2))
            with self.subTest(a=a):
                self.rt(m)

    def test_enum(self):
        for t in ("uint8", "uint16", "uint32"):
            for ordered in (True, False):
                self.rt(base(4, fields=[field("x", array(
                    t, [2, 0, None, 2], "enum", ordered=ordered,
                    levels=["b", "a", "", "unused " + E_ACUTE]))]))
        # No levels at all is fine as long as every element is missing.
        self.rt(base(4, fields=[field("x", array("uint8", [None] * 4, "enum",
                                                 levels=[]))]))

    def test_lists(self):
        ints = array("int16", [1, None, 3, 4])
        enum = array("uint8", [0, 1, None, 0], "enum", levels=["p", "q"])
        ref = array("uint32", [0, 1, None, 3], "ref", axis=0)
        text = array("string", ["a", "", None, KANJI])
        for child in (ints, enum, ref, text, array("bool", [True, None, False,
                                                            True])):
            self.rt(base(4, fields=[field("x", array(
                "list", [2, None, 0, 2], child=child))]))
        # There are no lists of lists.
        nested = array("list", [2, None, 0, 2], child=array(
            "list", [1, 0, None, 3], child=ints))
        self.refuse_build(base(4, fields=[field("x", nested)]), "D7.2",
                          "list of lists")
        self.rt(base(4, fields=[field("x", array(
            "list", [None, 0, 0, None], child=array("float32", [])))]))

    def test_dense(self):
        m = base(3)
        m["axes"].append(axis("f", 4))
        cells = [[1, 0, None, 4], [0, 0, 0, 0], [5, 6, 7, None]]
        for t in list(INT_RANGE) + ["float32", "float64"]:
            c = [[None if v is None else float(v) for v in r] for r in cells] \
                if t.startswith("f") else cells
            for size in (1, 5, 8, 100):
                x = mx.make_matrix("m", 0, 1, c, t, layout="dense",
                                   max_entries=size)
                m["matrices"] = [x]
                back = self.rt(m)
                self.assertEqual(mx.matrix_cells(back["matrices"][0]), c)
        c = [[v if v is None else v > 0 for v in r] for r in cells]
        m["matrices"] = [mx.make_matrix("m", 0, 1, c, "bool", layout="dense",
                                        max_entries=5)]
        self.assertEqual(mx.matrix_cells(self.rt(m)["matrices"][0]), c)

    def test_sparse(self):
        m = base(3)
        m["axes"].append(axis("f", 5))
        cells = [[0, 5, None, 0, 2], [0] * 5, [1, 0, 0, 0, None]]
        for t in list(INT_RANGE) + ["float32", "float64"]:
            for size in (1, 3, 100):
                x = mx.make_matrix("m", 0, 1, cells, t, layout="sparse",
                                   max_entries=size)
                m["matrices"] = [x]
                back = self.rt(m)
                self.assertEqual(mx.matrix_cells(back["matrices"][0]), cells)
        # The worked examples of section F10.2
        c = mx.make_matrix("m", 0, 1, cells[:1], "int8",
                           layout="sparse")["chunks"][0]
        self.assertEqual(c, {"row_count": 1, "offsets": [0, 3],
                             "indices": [1, 2, 4], "values": [5, None, 2]})
        c = mx.make_matrix("m", 0, 1, cells[:1], "int8", layout="sparse",
                           implicit_missing=True)["chunks"][0]
        self.assertEqual(c, {"row_count": 1, "offsets": [0, 4],
                             "indices": [0, 1, 3, 4], "values": [0, 5, 0, 2]})

    def test_implicit_missing(self):
        m = base(3)
        cells = [[0, 5, None], [5, None, None], [None, None, 0]]
        for sym in (False, True):
            for t in list(INT_RANGE) + ["float32", "float64", "bool"]:
                c = [[v if v is None or t != "bool" else v > 0 for v in r]
                     for r in cells]
                for size in (1, 3, 100):
                    x = mx.make_matrix("m", 0, 0, c, t, symmetric=sym,
                                       layout="sparse", max_entries=size,
                                       implicit_missing=True)
                    m["matrices"] = [x]
                    back = self.rt(m)["matrices"][0]
                    self.assertEqual(mx.matrix_cells(back), c)
                    self.assertEqual(sum(len(k["indices"]) for k in
                                         back["chunks"]), 3 if sym else 4)

    def test_sparse_special_floats(self):
        m = base(1)
        m["axes"].append(axis("f", 4))
        m["matrices"] = [mx.make_matrix(
            "m", 0, 1, [[math.nan, math.inf, 5e-324, None]], "float64",
            layout="sparse")]
        self.rt(m)

    def test_sparse_bool(self):
        m = base(3)
        m["axes"].append(axis("f", 3))
        t, f = True, False
        cells = [[t, f, t], [f, None, f], [f, t, f]]
        for omit in (True, False):
            x = mx.make_matrix("m", 0, 1, cells, "bool", layout="sparse",
                               omit_values=omit, max_entries=1)
            m["matrices"] = [x]
            self.assertEqual([c["values"] for c in x["chunks"]],
                             [None if omit else [t, t], [None],
                              None if omit else [t]])
            back = self.rt(m)
            self.assertEqual(mx.matrix_cells(back["matrices"][0]), cells)

    def test_symmetric(self):
        m = base(3)
        cells = [[1, 2, None], [2, 0, 3], [None, 3, 0]]
        for layout in ("dense", "sparse"):
            for size in (1, 3, 100):
                x = mx.make_matrix("d", 0, 0, cells, "int8", layout=layout,
                                   symmetric=True, max_entries=size)
                m["matrices"] = [x]
                back = self.rt(m)
                self.assertEqual(mx.matrix_cells(back["matrices"][0]), cells)

    def test_symmetric_maps(self):
        m = base(4)
        m["matrices"] = [mx.make_matrix(
            "d", 0, 0, [[0, 1], [1, 0]], "int8", layout="dense",
            symmetric=True, row_map=array("uint32", [3, 1]),
            col_map=array("uint32", [3, 1]))]
        self.rt(m)
        p = Patch(m)        # one array serves both sides
        self.assertEqual(p.get(MATRIX, 0, 8, "I"), p.get(MATRIX, 0, 12, "I"))
        # and it is the only one that may have two places
        p.set(MATRIX, 0, 49, "B", 0)
        self.bad(p.done(), "D7.1", "used twice")

    def test_maps(self):
        m = base(4)
        m["axes"].append(axis("f", 3))
        cells = [[1, 2], [3, 4], [5, 6]]
        m["matrices"] = [mx.make_matrix(
            "m", 0, 1, cells, "int8", row_map=array("uint32", [2, 0, 3]),
            col_map=array("uint32", [2, 0]))]
        m["fields"] = [
            field("batch", array("int8", [1, 2, 3]), "matrix_rows"),
            field("rt", array("int8", [1, 2]), "matrix_cols")]
        self.rt(m)

    def test_empty_matrices(self):
        m = base(0)
        m["axes"] += [axis("none", 0), axis("f", 3)]
        # No rows and no chunks, with and without columns
        for layout in ("dense", "sparse"):
            for cols, n in ((1, 0), (2, 3)):
                m["matrices"] = [mx.make_matrix("m", 0, cols, [], "int8",
                                                n_cols=n, layout=layout)]
                self.rt(m)
            # Rows but no columns: chunks are still needed
            x = mx.make_matrix("m", 2, 0, [[], [], []], "bool", layout=layout,
                               omit_values=True)
            self.assertEqual(len(x["chunks"]), 1)
            m["matrices"] = [x]
            self.rt(m)
            m["matrices"] = [mx.make_matrix("m", 0, 0, [], "int8",
                                            symmetric=True, layout=layout)]
            self.rt(m)
        # Rows left out by an empty map
        m = base(2)
        m["matrices"] = [mx.make_matrix("m", 0, 0, [], "int8", n_cols=2,
                                        row_map=array("uint32", []))]
        self.rt(m)

    def test_empty_file(self):
        self.rt(base(0))
        self.rt(base(1))
        m = base(0, fields=[field("a", array(t, [])) for t in ("bool",)])
        self.rt(m)
        for a in (array("string", []), array("float64", []),
                  array("uint8", [], "enum", levels=[]),
                  array("list", [], child=array("int8", []))):
            self.rt(base(0, fields=[field("a", a)]))

    def test_trees(self):
        m = base(5)
        f64 = "float64"
        # A cherry, a multifurcation, a single-child root and an absent tip
        m["trees"] = [
            tree([5, 5, 6, 6, 8, 6, 7, 8], name="a",
                 length=array(f64, [1, None, 0, 2, None, -1, .5, 3])),
            tree([5, 5, 5, 5, 5, 6], name="star", rooted=False,
                 label=array("string", [""]),
                 support=array("float64", [math.nan])),
            tree([5] * 5, name="no tips", length=array(f64, [0, None, 0, 0,
                                                             0]),
                 label=array("string", []), support=array(f64, [])),
        ]
        self.rt(m)
        e = base(0)
        e["trees"] = [tree([])]
        self.rt(e)
        m["axes"].append(axis("f", 1))
        m["trees"].append(tree([1, 2], 1, name="a"))
        self.rt(m)

    def test_hierarchies(self):
        m = base(1)
        m["axes"].append(axis("f", 3))
        m["fields"] = [
            field("k", array("uint8", [0, 0, None], "enum", levels=["B"]),
                  owner=1),
            field("p", array("string", ["x", None, None]), owner=1),
            field("pc", array("float32", [1, None, None]), owner=1),
            field("kc", array("uint8", [100, 50, 0]), owner=1)]
        m["hierarchies"] = [
            {"name": "h", "axis": 1, "levels": [
                {"field": 0, "confidence": 3}, {"field": 1, "confidence": 2}]},
            {"name": "h2", "axis": 1, "levels": [
                {"field": 0, "confidence": None}]}]
        self.rt(m)

    def test_attributes(self):
        every = [array(t, [None, 1]) for t in INT_RANGE]
        every += [array("float32", [None, .5]), array("float64", [None, .1]),
                  array("string", [None, "x"]), array("bool", [None, True]),
                  array("list", [None, 1], child=array("int8", [1])),
                  array("uint8", [None, 0], "enum", levels=["a"]),
                  array("int32", [None, 5], "date"),
                  array("uint32", [None, 0], "ref", axis=0)]
        m = base(1, attributes=[])
        for i, a in enumerate(every):
            m["attributes"].append(attr("t:seq%02d" % i, a, scalar=False))
        for i, a in enumerate(every):
            for j in range(2):
                b = copy.deepcopy(a)
                b["data"] = b["data"][j:j + 1]
                if a["type"] == "list" and j == 0:
                    b["child"]["data"] = []
                m["attributes"].append(attr("u:one%02d_%d" % (i, j), b))
        m["attributes"].append(attr("v:empty", array("int8", []),
                                    scalar=False))
        self.rt(m)

    def test_history(self):
        m = base(1)
        m["fields"] = [
            field("time", array("int64", [0, None], "datetime"), "history"),
            field("custom", array("float32", [0, 1]), "history")]
        self.rt(m)
        for f in m["fields"]:
            f["values"]["data"] = []
        self.rt(m)

    def test_history_columns(self):
        """Section D14: a registered name has its registered type."""
        text = array("string", ["a", None])
        two = array("string", [HASH, "0" * 64])
        values = {
            "string": text, "missing strings": array("string", [None, None]),
            "enum": array("uint8", [0, None], "enum", levels=["a"]),
            "bool": array("bool", [True, None]),
            "int8": array("int8", [1, None]),
            "float64": array("float64", [1.5, None]),
            "date": array("int32", [0, None], "date"),
            "datetime": array("int64", [0, None], "datetime"),
            "lists": array("list", [2, None], child=two),
            "empty lists": array("list", [0, None],
                                 child=array("string", [])),
            "lists of numbers": array("list", [2, None],
                                      child=array("int8", [1, 2])),
            "lists of enums": array("list", [1, None], child=array(
                "uint8", [0], "enum", levels=["a"]))}
        fits = {"string": ("string", "missing strings"),
                "string*": ("lists", "empty lists"),
                "number": ("int8", "float64"), "datetime": ("datetime",)}
        for name, want in mx.HISTORY_TYPES.items():
            for kind, v in values.items():
                m = base(1, fields=[field(name, v, "history")])
                with self.subTest(name=name, values=kind):
                    if kind in fits[want]:
                        self.rt(m)
                    else:
                        self.refuse(m, "D14", repr(name))
                    # In other letters, or on an axis, it is the user's.
                    m["fields"] = [field(name, v), field(name.upper(), v,
                                                         "history")]
                    m["axes"][0]["ids"] = ["S1", "S2"]
                    self.rt(m)

    def test_inputs(self):
        """Only a writer refuses what is not a hash."""
        for bad in ("x", None, HASH.upper(), HASH + "0"):
            m = base(1, fields=[field("inputs", array("list", [1, 0], child=(
                array("string", [bad]))), "history")])
            self.refuse_build(m, "D16.6", "'inputs'")
            warnings = []
            mx.loads(mx._build(m), warnings=warnings)
            self.assertEqual(len(warnings), 1, warnings)

    def test_add_step(self):
        """One more row, in new columns and in those that are there."""
        def rows(m):
            return {f["name"]: f["values"]["data"] for f in m["fields"]
                    if f["owner_type"] == "history"}

        a = base(1, fields=[field("age", array("int8", [1]))])
        before = copy.deepcopy(a)
        b = mx.add_step(a, tool="x", citations=["10.1/a", E_ACUTE], inputs=[])
        self.assertEqual(a, before)
        self.assertEqual(rows(b), {"tool": ["x"], "citations": [2],
                                   "inputs": [0]})
        self.rt(b)
        b["fields"].append(field("cost", array("uint8", [3]), "history",
                                 reason=array("uint8", [None], "enum",
                                              levels=["free"])))
        c = mx.add_step(b, time=5, inputs=[HASH], environment="{}",
                        duration=0)
        c = mx.add_step(c, version="1", action="y", parameters="{}")
        self.rt(c)
        self.assertEqual(rows(c), {
            "tool": ["x", None, None], "citations": [2, None, None],
            "inputs": [0, 1, None], "cost": [3, None, None],
            "time": [None, 5, None], "version": [None, None, "1"],
            "action": [None, None, "y"], "parameters": [None, None, "{}"],
            "environment": [None, "{}", None], "duration": [None, 0, None]})
        children = {f["name"]: f["values"]["child"]["data"]
                    for f in c["fields"] if f["values"]["type"] == "list"}
        self.assertEqual(children, {"citations": ["10.1/a", E_ACUTE],
                                    "inputs": [HASH]})
        for step, section in (({}, "model"), ({"tool": None}, "model"),
                              ({"Tool": "x"}, "model"),
                              ({"inputs": ["x"]}, "D16.6"),
                              ({"inputs": [None]}, "D16.6")):
            with self.assertRaises(MoxiError) as e:
                mx.add_step(a, **step)
            self.assertEqual(e.exception.section, section)

    def test_add_step_duration(self):
        """The type of the column stays when it can hold the number."""
        for type, old, new, want in (
                ("uint8", 60, 255, "uint8"), ("uint8", 60, 256, "float64"),
                ("uint8", 60, -1, "float64"), ("int8", 60, -128, "int8"),
                ("int64", 60, 0.5, "float64"), ("float32", 0.5, 2.5, "float32"),
                ("float32", 0.5, 0.1, "float64"),
                ("float64", 0.1, 7, "float64"),
                ("uint8", 60, math.nan, "float64"),
                ("int64", 2**63 - 1, 1, "int64"),
                ("int64", 2**63 - 1, 0.5, None)):
            m = base(1, fields=[field("duration", array(type, [old]),
                                      "history")])
            with self.subTest(type=type, new=new):
                if want is None:
                    with self.assertRaises(MoxiError):
                        mx.add_step(m, duration=new)
                    continue
                m = mx.add_step(m, duration=new)
                self.rt(m)
                self.assertEqual(m["fields"][0]["values"]["type"], want)
                self.assertEqual(m["fields"][0]["values"]["data"][0], old)
        m = base(1, fields=[field("duration", array("string", ["1"]),
                                  "history")])
        with self.assertRaises(MoxiError) as e:
            mx.add_step(m, duration=1)
        self.assertEqual(e.exception.section, "D14")

    def test_larger_blocks_and_speed(self):
        rnd = random.Random(2)
        n = 40000
        m = base(n)
        m["fields"] = [
            field("r", array("float64", [rnd.random() for _ in range(n)])),
            field("i", array("int32", [i // 7 for i in range(n)]))]
        self.rt(m)

    def test_version_is_optional_when_writing(self):
        m = base(1)
        del m["version"]
        self.assertEqual(self.load(mx.dumps(m)), base(1))

    def test_full_bitmap(self):
        """A validity bitmap with nothing missing: this writer never makes
        one."""
        m = base(4, fields=[field("b", array("int8", [1, 2, None, 4]))])
        p = Patch(m)
        p.poke(p.array_block(1, "validity"), 0, b"\x0f")
        p.set(ARRAY, 1, 32, "Q", 0)
        m["fields"][0]["values"]["data"][2] = 0
        self.assertEqual(self.load(p.done()), m)

    def test_everything_is_used_once(self):
        """Section D7.1: a small file could otherwise decode to a large one."""
        m = base(4, fields=[field("a", array("int8", [1, 2, 0, 4])),
                            field("b", array("int8", [1, 2, None, 4]))])
        p = Patch(m)
        # b uses the data block of a, whose third element is zero.
        p.set(ARRAY, 2, 8, "I", p.get(ARRAY, 1, 8, "I"))
        self.bad(p.done(), "D7.1", "used twice")
        p = Patch(m)
        p.set(FIELD, 1, 8, "I", p.get(FIELD, 0, 8, "I"))
        self.bad(p.done(), "D7.1", "used twice")
        # Nothing refers to array 2 any more; that is allowed.
        p = Patch(base(4, fields=[field("a", array("int8", [1, None, 0, 4]),
                                        reason=array("uint8", [None] * 4,
                                                     "enum", levels=[]))]))
        p.set(FIELD, 0, 12, "I", NONE)
        mx.loads(p.done())

    def test_unknown_table_and_longer_records(self):
        """Section D6.1: skip unknown tables, step by record_size."""
        data = mx.dumps(base(2), codec="none")
        t = len(data) - 80
        off, size = struct.unpack_from("<QQ", data, t)
        d = data[off:off + size]
        entries = [list(struct.unpack_from("<HHIQQ", d, 8 + 24 * i))
                   for i in range(11)]
        for critical in (0, 1):
            body, es = b"", []
            for tid, fl, rs, cnt, at in entries + [[99, critical, 8, 2, 0]]:
                recs = [d[at + rs * i:at + rs * (i + 1)] for i in range(cnt)] \
                    if tid != 99 else [b"abcdefgh"] * 2
                if tid > 1 and tid != 99:
                    recs, rs = [r + b"\xff" * 8 for r in recs], rs + 8
                es.append((tid, fl, rs, cnt, 8 + 24 * 12 + len(body)))
                body += b"".join(recs)
                body += bytes(-len(body) % 8)
            nd = struct.pack("<II", 12, 0) + b"".join(
                struct.pack("<HHIQQ", *e) for e in es) + body
            out = data[:off] + nd
            out += struct.pack("<QQQIBBBB", off, len(nd), len(nd),
                               zlib.crc32(nd), 0, 0, 1, 0)
            out += struct.pack("<Q", len(out) + 48) + b"\x89MOXIEND"
            out = stamped(out + bytes(32))
            if critical:
                self.bad(out, "D1", "unknown critical", MoxiUnsupported)
            else:
                self.assertEqual(self.load(out), base(2))

    def test_reserved_bytes_are_ignored_with_a_warning(self):
        p = Patch(base(1))
        p.buf[12] = 7
        p.set(AXIS, 0, 2, "B", 1)
        warnings = []
        self.assertEqual(self.load(p.done(), warnings=warnings), base(1))
        self.assertEqual(len(warnings), 2, warnings)

    def test_auto_layout(self):
        # 200 columns: sparse needs 8 * 2 + 5 * stored bytes, dense 200
        row = [1] * 36 + [0] * 164
        self.assertEqual(mx.make_matrix("m", 0, 1, [row], "int8")["layout"],
                         "sparse")
        row[36] = 1
        self.assertEqual(mx.make_matrix("m", 0, 1, [row], "int8")["layout"],
                         "dense")
        # and without its missing cells, when there are more of them than zeros
        for zeros, missing, want in ((90, 80, ("sparse", False)),
                                     (90, 90, ("dense", False)),
                                     (30, 164, ("sparse", True)),
                                     (30, 163, ("dense", False)),
                                     (164, 30, ("sparse", False)),
                                     (100, 100, ("dense", False))):
            row = [None] * missing + [0] * zeros + [1] * 200
            row = row[:200] if zeros + missing <= 200 else row
            x = mx.make_matrix("m", 0, 1, [row], "int8")
            n = len(row)
            size = {("dense", False): n,
                    ("sparse", False): 16 + 5 * sum(v != 0 for v in row),
                    ("sparse", True): 16 + 5 * (n - row.count(None))}
            self.assertEqual((x["layout"], x["implicit_missing"]),
                             min(size, key=size.get), size)


class TestCorruptFrame(Base):
    """Sections D3 to D5: header, trailer and blocks."""

    def setUp(self):
        self.model = full_model()
        self.p = Patch(self.model)

    def test_patch_is_neutral(self):
        self.assertEqual(self.load(self.p.done()), self.model)

    def test_magic(self):
        for i in range(9):
            q = Patch(self.model)
            q.buf[i] ^= 0x80
            self.bad(q.done(), "D3", "magic")
        self.p.buf[-33] ^= 1
        self.bad(self.p.done(), "D4", "end magic")

    def test_version(self):
        for at, v in ((9, 1), (10, 1), (10, 2), (10, 4)):
            q = Patch(self.model)
            q.buf[at] = v
            self.bad(q.done(), "D1", "version", MoxiUnsupported)

    def test_truncated(self):
        data = mx.dumps(self.model)
        for n in (0, 5, 9, 16, 40, 63, 64, 100, len(data) // 2, len(data) - 1):
            with self.subTest(n=n), self.assertRaises(MoxiError):
                mx.loads(data[:n])
        with self.assertRaises(MoxiError):
            mx.loads(data + b"\0")
        cut = data[:200] + data[208:]
        self.bad(cut, "D4", "file_size")

    def test_crc(self):
        off, _ = self.p.block(0)
        self.p.buf[off + 1] ^= 1
        self.bad(self.p.done(crcs=False), "D5.1", "block 0: CRC")
        q = Patch(self.model)
        q.set(AXIS, 0, 0, "B", 2)
        self.bad(q.done(dir_crc=False), "D5.1", "directory block: CRC")

    def test_every_byte_of_a_compressed_file(self):
        """Any single corrupted byte is found, reserved bytes included."""
        m = base(2, fields=[field("x", array("int32", [1, None]))])
        data = mx.dumps(m)
        for i in range(len(data)):
            b = bytearray(data)
            b[i] ^= 0x55
            with self.subTest(i=i):
                with self.assertRaises(MoxiError):
                    mx.loads(bytes(b))

    def test_descriptor(self):
        cases = [
            (0, "Q", 17, "D5.1", "multiple of 8"),
            (0, "Q", 0, "D5.1", "between the header"),
            (0, "Q", 1 << 60, "D5.1", "between the header"),
            (8, "Q", 1 << 60, "D5.1", "between the header"),
            (16, "Q", 9, "D5.2", "stored_size"),
            (30, "B", 4, "D5.1", "item_size"),
            (30, "B", 3, "D5.1", "item_size"),
        ]
        for at, fmt, v, section, text in cases:
            q = Patch(self.model)
            q.set(BLOCK, 0, at, fmt, v)
            with self.subTest(at=at, v=v):
                self.bad(q.done(), section, text)
        for at in (28, 29):
            q = Patch(self.model)
            q.set(BLOCK, 0, at, "B", 3)
            self.bad(q.done(), "D1", "unknown", MoxiUnsupported)
        q = Patch(self.model)
        q.set(BLOCK, 1, 29, "B", 1).set(BLOCK, 1, 30, "B", 8)
        self.assertNotEqual(q.block(1)[1] % 8, 0)
        self.bad(q.done(), "D5.1", "multiple of item_size")

    def test_empty_block(self):
        p = Patch(base(1, fields=[field("a", array("string", [""]))]))
        i = p.get(ARRAY, 1, 12, "I")
        self.assertEqual(p.block(i)[1], 0)
        q = copy.deepcopy(p)
        q.set(BLOCK, i, 28, "B", 1)
        self.bad(q.done(), "D5.1", "empty block")
        q = copy.deepcopy(p).set(BLOCK, i, 24, "I", 1)
        self.bad(q.done(crcs=False), "D5.1", "crc32 0")
        q = copy.deepcopy(p).set(BLOCK, i, 30, "B", 8)
        self.bad(q.done(), "D5.1", "item_size")
        # Any aligned offset up to the directory will do.
        for at in range(16, p.dir + 1, 8):
            mx.loads(copy.deepcopy(p).set(BLOCK, i, 0, "Q", at).done())
        for at, text in ((8, "between the header"), (p.dir + 8, "after the "
                                                     "start")):
            q = copy.deepcopy(p).set(BLOCK, i, 0, "Q", at)
            self.bad(q.done(), "D5.1", text)

    def test_trailer_padding(self):
        data = mx.dumps(base(1), codec="none")
        def longer(n):
            t = len(data) - 80
            return stamped(data[:t] + bytes(n) + data[t:t + 32] + struct.pack(
                "<Q", len(data) + n) + data[t + 40:])
        self.assertEqual(longer(0), data)
        self.bad(longer(4), "D4", "multiple of 8")
        self.bad(longer(8), "D4", "8 bytes between")

    def test_overlap(self):
        self.p.set(BLOCK, 1, 0, "Q", self.p.block(0)[0])
        self.bad(self.p.done(), "D5.1", "overlaps")

    def test_block_over_the_directory(self):
        self.p.set(BLOCK, -1, 0, "Q", self.p.dir + 8)
        self.bad(self.p.done(), "D6", "after the directory")

    def test_gaps(self):
        off, size = self.p.block(1)
        self.assertNotEqual(size % 8, 0)
        self.p.buf[off + size] = 1
        self.bad(self.p.done(), "D5.1", "is not zero")
        p = Patch(base(4, fields=[field("x", array("int32", [1, 2, 3, 4]))]))
        i = p.get(ARRAY, 1, 8, "I")
        p.set(BLOCK, i, 0, "Q", p.block(i)[0] + 8)
        p.set(BLOCK, i, 8, "Q", 8).set(BLOCK, i, 16, "Q", 8)
        self.bad(p.done(), "D5.1", "is 8 bytes")

    def test_verification(self):
        """Damage that no other rule finds, and the option to ignore it."""
        data = mx.dumps(self.model, codec="none")
        t = len(data) - 80
        off, size = self.p.block(1)
        reserved = self.p.rec(MATRIX, 0) + 52
        for at in (11, 15, t + 31, *range(t + 48, t + 80)):
            for bit in (0x01, 0x80):
                b = bytearray(data)
                b[at] ^= bit
                with self.subTest(at=at, bit=bit):
                    self.bad(bytes(b), "D4.1", "changed or damaged")
                    got = mx.loads(bytes(b), verify=False)
                    if at < t + 48:
                        self.assertEqual(got["sha256"], mx.file_sha256(data))
                        self.assertEqual(got["sha256"], data[-32:].hex())
                    else:
                        self.assertNotEqual(got["sha256"], mx.file_sha256(data))
                    del got["sha256"]
                    self.assertEqual(got, self.model)
        # In padding, the rule on zeros speaks first.
        b = bytearray(data)
        b[off + size] ^= 1
        self.bad(bytes(b), "D5.1", "is not zero")
        # A reserved byte in a record, with the CRC of the directory made good
        self.p.buf[reserved] ^= 1
        good = self.p.done()
        self.assertEqual(self.load(good), self.model)
        self.bad(good[:-32] + data[-32:], "D4.1", "changed or damaged")
        # The same content in other bytes is another file.
        self.assertNotEqual(mx.file_sha256(good), mx.file_sha256(data))
        self.assertNotEqual(mx.file_sha256(mx.dumps(self.model)),
                            mx.file_sha256(data))

    def test_limit(self):
        data = mx.dumps(self.model)
        with self.assertRaises(MoxiLimit) as e:
            mx.loads(data, max_decoded_size=100)
        self.assertEqual(e.exception.section, "D17.2")
        # The directory counts too.
        p = self.p
        total = p.dir_size + sum(p.get(BLOCK, i, 16, "Q")
                                 for i in range(p.tables[BLOCK][2]))
        mx.loads(data, max_total_size=total)
        with self.assertRaises(MoxiLimit) as e:
            mx.loads(data, max_total_size=total - 1)
        self.assertEqual(e.exception.section, "D17.2")
        # By default, a small file may decode to 2^31 bytes at most.
        p.set(BLOCK, 0, 16, "Q", 1 << 31).set(BLOCK, 0, 28, "B", 1)
        with self.assertRaises(MoxiLimit) as e:
            mx.loads(p.done())
        self.assertIn("the file decodes to", str(e.exception))

    def frame(self, stored, decoded):
        """A file whose only field is one zstd block with these bytes."""
        n = 4000
        m = base(1)
        m["attributes"] = [attr("x:y", array("uint8", [0] * n), scalar=False)]
        p = Patch(m)
        i = p.get(ARRAY, -1, 8, "I")
        self.assertEqual(i, p.tables[BLOCK][2] - 1)
        off, _ = p.block(i)
        cut = bytes(-len(stored) % 8)
        buf = bytearray(p.buf[:off] + stored + cut + p.buf[p.dir:])
        shift = p.dir - (off + len(stored) + len(cut))
        p.buf = buf
        p.dir -= shift
        p.trailer -= shift
        p.tables = {k: (a - shift, b, c, d - shift)
                    for k, (a, b, c, d) in p.tables.items()}
        struct.pack_into("<Q", p.buf, p.trailer, p.dir)
        struct.pack_into("<Q", p.buf, p.trailer + 32, len(p.buf))
        p.set(BLOCK, i, 8, "Q", len(stored)).set(BLOCK, i, 16, "Q", decoded)
        p.set(BLOCK, i, 28, "B", 1)
        return p.done()

    def test_zstd(self):
        good = mx._zstd_compress(bytes(4000), 3)
        self.assertEqual(self.load(self.frame(good, 4000))["attributes"][-1]
                         ["value"]["data"], [0] * 4000)
        self.bad(self.frame(good + good, 4000), "D5.2", "bytes follow")
        self.bad(self.frame(good + b"\0", 4000), "D5.2", "bytes follow")
        self.bad(self.frame(good[:-1], 4000), "D5.2", "cut short")
        self.bad(self.frame(good, 3999), "D5.2", "content size")
        self.bad(self.frame(b"\0" * 20, 4000), "D5.2", "not a Zstandard")
        # A content checksum is not written, but accepted when it is right.
        self.assertEqual(good[4] & 4, 0)
        summed = bytearray(good + bytes.fromhex("00000000"))
        summed[4] |= 4
        self.bad(self.frame(bytes(summed), 4000), "D5.2", "zstd:")

    def test_zstd_handmade_frames(self):
        magic = bytes.fromhex("28b52ffd")
        # One RLE block of 4000 zeros: no content size, 8 KiB window
        rle = ((4000 << 3) | (1 << 1) | 1).to_bytes(3, "little") + b"\0"
        warnings = []
        mx.loads(self.frame(magic + b"\x00\x18" + rle, 4000),
                 warnings=warnings)
        self.assertEqual(len(warnings), 1, warnings)
        self.bad(self.frame(magic + b"\x00\x18" + rle, 4001), "D5.2",
                 "does not decode")
        self.bad(self.frame(magic + b"\x00\x18" + rle, 3999), "D5.2",
                 "does not decode")
        # Window descriptor 2^28; dictionary id 5
        self.bad(self.frame(magic + b"\x00\x90" + rle, 4000), "D5.2", "window")
        self.bad(self.frame(magic + b"\x01\x18\x05" + rle, 4000), "D5.2",
                 "dictionary")


class TestCorruptDirectory(Base):
    """Sections D6 and D7: tables and arrays."""

    def setUp(self):
        self.p = Patch(full_model())

    def test_entries(self):
        cases = [
            (ARRAY, 0, "H", BLOCK, "D6.1", "sorted"),
            (ATTR, 0, "H", 12, "D1", "unknown critical"),
            (ARRAY, 2, "H", 0, "D6.2", "not marked critical"),
            (ARRAY, 4, "I", 39, "D6.1", "not a multiple of 8"),
            (ARRAY, 4, "I", 32, "D6.1", "smaller than 40"),
            (LEVEL, 4, "I", 0, "D6.1", "smaller than 8"),
            (ARRAY, 8, "Q", 1 << 60, "D6.1", "inside the directory"),
            (ARRAY, 16, "Q", 1 << 60, "D6.1", "inside the directory"),
            (ARRAY, 16, "Q", 0, "D6.1", "overlaps the table entries"),
            (NAMES, 4, "I", 2, "D6.1", ""),
        ]
        for table, at, fmt, v, section, text in cases:
            q = Patch(full_model())
            q.entry(table, at, fmt, v)
            with self.subTest(table=table, at=at, v=v):
                with self.assertRaises(MoxiError) as e:
                    mx.loads(q.done())
                self.assertTrue(e.exception.section.startswith(section))
                self.assertIn(text, str(e.exception))
        q = Patch(full_model())
        q.entry(ARRAY, 16, "Q", q.tables[BLOCK][3] - q.dir)
        self.bad(q.done(), "D6.1", "overlaps")
        q = Patch(full_model())
        q.entry(ARRAY, 16, "Q", q.tables[ARRAY][3] - q.dir + 4)
        self.bad(q.done(), "D6.1", "multiple of 8")
        # A table goes missing: the last entry gets an unknown, optional id
        q = Patch(full_model())
        q.entry(ATTR, 0, "H", 12).entry(ATTR, 2, "H", 0)
        self.bad(q.done(), "D6.2", "ATTR is absent")
        q = Patch(full_model())
        struct.pack_into("<I", q.buf, q.dir, 1 << 30)
        self.bad(q.done(), "D6.1", "do not fit")

    def test_names(self):
        n = self.p.tables[NAMES][2]
        for count in (n - 1, n - 2):    # the last zero byte is not there
            self.p.entry(NAMES, 8, "Q", count)
            self.bad(self.p.done(), "D6.3", "no zero byte")
        q = Patch(full_model())
        q.buf[q.tables[NAMES][3] + 2] = 0           # one name becomes two
        self.bad(q.done(), "D6.3", "names for")
        q = Patch(full_model())
        q.entry(AXIS, 8, "Q", 2)                    # one record fewer
        self.bad(q.done(), "D6.3", "names for")
        q = Patch(full_model())
        q.buf[q.tables[NAMES][3]] = 0xFF
        self.bad(q.done(), "D2", "UTF-8")

    def test_names_in_order(self):
        """Section D6.3: the names of the records of six tables, in order."""
        m = full_model()
        _, _, count, off = self.p.tables[NAMES]
        self.assertEqual(bytes(self.p.buf[off:off + count]), b"".join(
            x["name" if "name" in x else "key"].encode() + b"\0"
            for t in ("axes", "fields", "matrices", "trees", "hierarchies",
                      "attributes") for x in m[t]))

    def patch_array(self, values, section, text, *sets, kind=MoxiError):
        """Field 0 is array 1; `sets` are (offset, format, value)."""
        p = Patch(base(4, fields=[field("x", values)]))
        for at, fmt, v in sets:
            p.set(ARRAY, 1, at, fmt, v)
        self.bad(p.done(), section, text, kind)

    def test_array_records(self):
        i8 = array("int8", [1, None, 3, 4])
        full = array("int8", [1, 2, 3, 4])
        text = array("string", ["a", "b", "c", "d"])
        enum = array("uint8", [0, 0, 1, 1], "enum", levels=["a", "b"])
        listy = array("list", [1, 1, 1, 1], child=full)
        cases = [
            (i8, "D1", "type: unknown code", (0, "B", 14)),
            (i8, "D1", "never valid", (0, "B", 0)),
            (i8, "D1", "logical type: unknown", (1, "B", 5)),
            (i8, "D1", "unknown flag bits 0x2", (2, "H", 2)),
            (enum, "D1", "unknown flag bits 0x8000", (2, "H", 0x8001)),
            (i8, "D7.1", "ordered flag", (2, "H", 1)),
            (i8, "D7.1", "logical_param", (20, "I", 1)),
            (i8, "D7.4", "physical type", (1, "B", 2)),
            (text, "D7.4", "physical type", (1, "B", 1)),
            (i8, "D7.3", "null_count is 2", (32, "Q", 2)),
            (full, "D7.3", "no validity block", (32, "Q", 1)),
            (i8, "D7.1", "no BLOCK record", (4, "I", 1000)),
            (i8, "D7.1", "no BLOCK record", (8, "I", 1000)),
            (i8, "D7.1", "is NONE", (8, "I", NONE)),
            (text, "D7.2", "without an extra_block", (12, "I", NONE)),
            (full, "D7.2", "extra_block on type", (12, "I", 7)),
            (full, "D7.2", "child_array on type", (16, "I", 4)),
            (enum, "D7.2", "is NONE", (16, "I", NONE)),
            (listy, "D7.2", "is NONE", (16, "I", NONE)),
            (listy, "D7.2", "no ARRAY record", (16, "I", 99)),
            (full, "D7.2", "data block", (24, "Q", 5)),
            (i8, "D7.3", "validity block", (24, "Q", 9)),
            (text, "D7.2", "data block", (24, "Q", 3)),
            (enum, "D7.1", "logical_param", (20, "I", 1)),
            (full, "D7.2", "data block", (24, "Q", 1 << 62)),
        ]
        for values, section, message, *sets in cases:
            with self.subTest(message=message, sets=sets):
                self.patch_array(values, section, message, *sets)

    def test_list_of_lists(self):
        def listy():
            return array("list", [1, 1, 1, 1], child=array("int8", [0] * 4))
        p = Patch(base(4, fields=[field("a", listy()), field("b", listy())]))
        self.assertEqual([p.get(ARRAY, i, 0, "B") for i in range(1, 5)],
                         [13, 2, 13, 2])
        p.set(ARRAY, 1, 16, "I", 3)     # the list of b in that of a
        p.set(FIELD, 1, 8, "I", 2)
        self.bad(p.done(), "D7.2", "list of lists")

    def test_enum_levels_must_be_strings(self):
        p = Patch(base(2, fields=[
            field("a", array("int8", [1, 2])),
            field("b", array("uint8", [0, 0], "enum", levels=["x"]))]))
        p.set(FIELD, 0, 8, "I", 3)      # the two arrays change places
        p.set(ARRAY, 2, 16, "I", 1)
        self.bad(p.done(), "D7.4", "not a string array")

    def test_bitmap_padding(self):
        p = Patch(base(3, fields=[field("a", array("bool", [True, None,
                                                            False]))]))
        for which in ("data", "validity"):
            q = copy.deepcopy(p)
            off, _ = q.array_block(1, which)
            q.buf[off] |= 0x80
            self.bad(q.done(), "D2", "unused bits")

    def test_data_under_missing(self):
        for t, v in (("int8", b"\1"), ("float32", b"\0\0\0\x80"),
                     ("float64", b"\0" * 6 + b"\xf8\x7f"), ("bool", b"\2")):
            p = Patch(base(3, fields=[field("a", array(t, [None, None,
                                                           None]))]))
            p.poke(p.array_block(1), 0, v)
            with self.subTest(type=t):
                self.bad(p.done(), "D7.3", "is not zero")
        for a in (array("string", ["a", "b", "c"]),
                  array("list", [1, 1, 1], child=array("int8", [1, 2, 3]))):
            m = base(3, fields=[field("a", a), field("b", array(
                "int8", [1, None, 3]))])
            p = Patch(m)
            j = p.get(FIELD, 1, 8, "I")     # its bitmap goes to array 1
            p.set(ARRAY, 1, 4, "I", p.get(ARRAY, j, 4, "I"))
            p.set(ARRAY, 1, 32, "Q", 1)
            p.set(ARRAY, j, 4, "I", NONE).set(ARRAY, j, 32, "Q", 0)
            self.bad(p.done(), "D7.3", "is not zero")

    def test_offsets(self):
        for a in (array("string", ["a", "b", "c"]),
                  array("list", [1, 1, 1], child=array("int8", [1, 2, 3]))):
            for at, v, text in ((0, 1, "offsets[0]"), (1, 3, "decrease"),
                                (3, 2, "last offset"), (3, 4, "last offset"),
                                (3, 2**64 - 1, "last offset")):
                p = Patch(base(3, fields=[field("a", a)]))
                p.poke(p.array_block(1), 8 * at, struct.pack("<Q", v))
                with self.subTest(a=a["type"], at=at, v=v):
                    self.bad(p.done(), "D7.2", text)

    def test_utf8_split_across_elements(self):
        """Valid as one run of bytes, but not element by element."""
        p = Patch(base(2, fields=[field("a", array("string", [E_ACUTE,
                                                              "b"]))]))
        p.poke(p.array_block(1), 8, struct.pack("<Q", 1))
        self.bad(p.done(), "D2", "UTF-8")


class TestInvalidModels(Base):
    """Broken rules about content: both the writer and the reader object."""

    def with_axis(self, n=4):
        m = base(3)
        m["axes"].append(axis("f", n))
        return m

    def test_values(self):
        cases = [
            (array("uint8", [0, 2, 0], "enum", levels=["a", "b"]), "D7.4",
             "code out of range"),
            (array("uint8", [0, 1, 0], "enum", levels=["a", "a"]), "D7.4",
             "repeated"),
            (array("uint8", [0, 1, 0], "enum", levels=["a", None]), "D7.4",
             "missing"),
            (array("int8", [0, 1, 0], "enum", levels=["a", "b"]), "D7.4",
             "physical type"),
            (array("uint32", [0, 3, 0], "ref", axis=0), "D7.4", "ref value"),
            (array("uint32", [0, 1, 0], "ref", axis=9), "D7.4", "no AXIS"),
            (array("uint8", [0, 1, 0], "ref", axis=0), "D7.4", "physical type"),
            (array("int64", [0, 1, 0], "date"), "D7.4", "physical type"),
            (array("list", [1, 1, 0], child=array("int8", [1])), "D7.2",
             "last offset"),
            (array("string", ["a", "\0", ""]), "D2", "zero byte"),
            (array("int8", [1, 2]), "D9.3", "2 elements, not 3"),
        ]
        for values, section, text in cases:
            with self.subTest(values=values):
                self.refuse(base(3, fields=[field("x", values)]), section,
                            text)

    def test_unserialisable(self):
        cases = [
            (array("int8", [128, 0, 0]), "D7.2", "fit"),
            (array("uint8", [-1, 0, 0]), "D7.2", "fit"),
            (array("float32", [1e300, 0, 0]), "D7.2", "fit"),
            (array("float32", [0.1, 0, 0]), "D16.3", "representable"),
            (array("int8", [1.5, 0, 0]), "model", ""),
            (array("int8", [True, 0, 0]), "model", ""),
            (array("bool", [1, 0, 0]), "model", ""),
            (array("string", [b"a", "", ""]), "model", ""),
            (array("string", [chr(0xD800), "", ""]), "D2", "Unicode"),
            (array("list", [-1, 1, 0], child=array("int8", [])), "model", ""),
            (array("float16", [0, 0, 0]), "model", ""),
            (array("int8", [0, 0, 0], "decimal"), "model", ""),
            ({"type": "int8", "logical": "none"}, "model", "'data'"),
            ({"type": "int8", "logical": "none", "data": [], "x": 1}, "model",
             "unknown key"),
        ]
        for values, section, text in cases:
            with self.subTest(values=values):
                self.refuse_build(base(3, fields=[field("x", values)]),
                                  section, text)
        self.refuse_build(base(3, extra=1), "model", "unknown key")
        self.refuse_build(base(3, version=[1, 0]), "D1")

    def test_axes(self):
        m = base(2)
        m["axes"] = []
        self.refuse(m, "D8.1", "no sample axis")
        for ids, section, text in ((["a", "a"], "D8.1", "repeated"),
                                   (["a", ""], "D8.1", "empty"),
                                   (["a", None], "D8.1", "missing")):
            m = base(2)
            m["axes"][0]["ids"] = ids
            self.refuse(m, section, text)
        m = base(2)
        m["axes"][0]["feature"] = True
        self.refuse(m, "D8.1", "sample axis")
        m = base(2)
        m["axes"].append(axis("f", 1, "yes"))
        self.refuse_build(m, "model", "'yes'")
        m["axes"][1] = axis("samples", 1)
        self.refuse(m, "D8.1", "repeated")
        m["axes"][1] = axis("", 1)
        self.refuse(m, "D8.1", "empty")
        p = Patch(base(2))
        p.set(AXIS, 0, 8, "Q", 3)
        self.bad(p.done(), "D8.1", "2 elements, not 3")
        m = base(2)
        m["axes"] += [axis("f", 1), axis("g", 1, False)]
        self.assertEqual([a["feature"] for a in self.rt(m)["axes"]],
                         [False, True, False])
        for flags in (2, 3, 128):
            p = Patch(m)
            p.set(AXIS, 1, 0, "B", flags)
            self.bad(p.done(), "D8.1", "bits 1 to 7")

    def test_structural_keys(self):
        def model(*attributes, feature=False, **values):
            """A table with these fields, and subjects."""
            m = base(3)
            m["axes"] += [axis("who", 2, feature), axis("dose", 2, False)]
            m["fields"] = [field(k, v, owner=2) for k, v in values.items()]
            m["attributes"] += attributes
            m["attributes"].sort(key=lambda a: (
                a["owner_type"] != "file", a["owner"], a["key"]))
            return m

        def key(k, name, *owner, scalar=True):
            return attr(k + "_key", array("string", [name]), *owner,
                        scalar=scalar)
        who = array("uint32", [1, 0], "ref", axis=1)
        of = array("uint32", [2, None], "ref", axis=0)
        day = array("int32", [1, 2], "date")
        a = ("axis", 2)
        subject = key("subject", "s")
        m = self.rt(model(subject, key("time", "t"), s=who, t=day))
        self.assertEqual([mx.axis_key(m, 2, k) for k in mx.STRUCTURAL],
                         [0, 1, None])
        self.assertIsNone(mx.axis_key(m, 1, "subject_key"))
        m = self.rt(model(key("subject", "s", *a), key("subject", "o"),
                          s=who, o=who))
        self.assertEqual(mx.axis_key(m, 2, "subject_key"), 0)
        m = self.rt(model(key("time", None), s=who))
        self.assertIsNone(mx.axis_key(m, 2, "time_key"))
        m = self.rt(model(subject, key("subject", None, *a), key(
            "time", None), s=array("string", ["knee", "hip"]), t=day))
        self.assertIsNone(mx.axis_key(m, 2, "subject_key"))
        self.assertIsNone(mx.axis_key(m, 2, "time_key"))
        for t in ("int8", "uint64", "float32", "float64"):
            self.rt(model(key("time", "t"), t=array(t, [1, None])))
        self.rt(model(key("time", "t"), t=array(
            "uint8", [0, 1], "enum", levels=["a", "b"], ordered=True)))

        run = key("batch", "r")
        for r in (array("string", ["1", None]), array(
                "uint8", [0, 1], "enum", levels=["a", "b"], ordered=False),
                array("uint32", [1, 0], "ref", axis=2), who, of):
            m = self.rt(model(run, r=r))
            self.assertEqual(mx.axis_key(m, 2, "batch_key"), 0)
        for s, feature in ((who, False), (who, True), (of, False)):
            m = self.rt(model(subject, feature=feature, s=s))
            self.assertEqual(mx.axis_key(m, 2, "subject_key"), 0)

        def bad(text, *attributes, section="D15.3", **values):
            self.refuse(model(*attributes, **values), section, text)
        bad("no axis has", key("subject", "x"), s=who)
        bad("does not have", subject, key("time", "x", *a), s=who)
        for s in (array("int8", [1, 2]), array("bool", [True, None]), day):
            bad("not an enum, a string or a ref", subject, s=s)
        for t in (array("string", ["a", "b"]), array("bool", [True, None]),
                  who, array("list", [1, 1], child=day)):
            bad("no time", key("time", "t"), t=t)
        for r in (array("int8", [1, 2]), array("bool", [True, None]), day,
                  array("list", [1, 1], child=day)):
            bad("names no batch", run, r=r)
        bad("no axis has", run, s=who)
        bad("does not have", key("batch", "x", *a), s=who)
        bad("no axis has", subject, key("subject", None, *a), x=who)
        bad("or a ref", subject, key("subject", None, "axis", 1), s=day)
        bad("one string, and is a sequence", key("subject", "s", scalar=False),
            section="D13.1", s=who)
        bad("one string, and is one value of type int8", subject,
            attr("subject_key", array("int8", [None]), *a), section="D13.1",
            s=of)
        bad("one string, and is one value of type int8", subject,
            attr("time_key", array("int8", [1])), section="D13.1", s=who)

    def test_longest_axis(self):
        """Known from the record alone, before anything is decoded."""
        p = Patch(base(2))
        p.set(AXIS, 0, 8, "Q", 2**32 - 2)
        self.bad(p.done(), "D8.1", "2 elements, not 4294967294")
        p.set(AXIS, 0, 8, "Q", 2**32 - 1)
        self.bad(p.done(), "D8.1", "more than a file can number")
        p = Patch(base(1, trees=[tree([1, 2])]))
        p.set(TREE, 0, 8, "Q", 2**32 - 1)
        self.bad(p.done(), "D11.2", "more than a file can number")

    def test_fields(self):
        i8 = array("int8", [1, 2, 3])
        a, b = field("a", i8), field("b", i8)
        self.refuse(base(3, fields=[a, a]), "D9.3", "repeated")
        self.refuse(base(3, fields=[field("", i8)]), "D9.3", "empty")
        m = self.with_axis(3)
        m["fields"] = [field("a", i8, owner=1), b]
        self.refuse(m, "D9.3", "sorted")
        self.refuse(base(3, fields=[field("a", i8, "history"), b]), "D9.3",
                    "sorted")
        self.refuse(base(3, fields=[field("a", i8, owner=1)]), "D9.2",
                    "no AXIS")
        self.refuse(base(3, fields=[field("a", i8, "matrix_rows")]), "D9.2",
                    "no MATRIX")
        self.refuse(base(3, fields=[field("a", i8, "file")]), "D9.2", "owned")
        self.refuse(base(3, fields=[field("a", i8, "history", 1)]), "D9.2",
                    "not 0")
        self.refuse(base(3, fields=[field("a", i8, "history"), field(
            "b", array("int8", [1]), "history")]), "D9.3", "elements")
        p = Patch(base(3, fields=[a]))
        p.set(FIELD, 0, 0, "B", 9)
        self.bad(p.done(), "D1", "owner_type: unknown", MoxiUnsupported)

    def test_reasons(self):
        v = array("int8", [1, None, None])
        for reason, text in (
                (array("uint8", [0, 0, None], "enum", levels=["r"]),
                 "is present"),
                (array("uint8", [None, 0], "enum", levels=["r"]), "elements"),
                (array("string", [None, "r", None]), "logical type")):
            self.refuse(base(3, fields=[field("a", v, reason=reason)]), "D9.4",
                        text)

    def matrix(self, section, text, cells=((1, 0, 0, 2), (0, 0, 0, 0),
                                           (0, 3, 0, 4)), kw=(), chunk=(),
               **change):
        m = self.with_axis(4)
        x = mx.make_matrix("m", 0, 1, [list(r) for r in cells], "int8",
                           **{"layout": "sparse", **dict(kw)})
        x.update(change)
        for k, v in dict(chunk).items():
            x["chunks"][0][k] = v
        m["matrices"] = [x]
        self.refuse(m, section, text)

    def test_matrices(self):
        # indices 0 3 | | 1 3, offsets 0 2 2 4, values 1 2 3 4
        go = self.matrix
        go("D10.1", "dense, but", kw={"layout": "dense"}, implicit_missing=True)
        go("D10.3", "do not increase", chunk={"indices": [3, 0, 1, 3]})
        go("D10.3", "do not increase", chunk={"indices": [0, 0, 1, 3]})
        go("D10.3", "out of range", chunk={"indices": [0, 4, 1, 3]})
        go("D10.3", "decrease", chunk={"offsets": [0, 3, 2, 4]})
        go("D10.3", "offsets[0]", chunk={"offsets": [1, 2, 2, 4]})
        go("D10.3", "elements", chunk={"offsets": [0, 2, 2, 3]})
        go("D10.3", "elements", chunk={"offsets": [0, 2, 4]})
        go("D10.3", "missing", chunk={"indices": [0, None, 1, 3]})
        go("D10.3", "values_array is NONE", chunk={"values": None})
        go("D10.3", "indices_array is NONE", chunk={"indices": None})
        go("D10.3", "offsets_array is NONE", chunk={"offsets": None})
        go("D10.3", "past the last row", chunk={"row_count": 4})
        go("D10.3", "cover 0 of 3", chunks=[])
        go("D10.1", "the name is empty", name="")
        go("D10.1", "no AXIS", row_axis=7)
        go("D10.1", "4 entries and the axis 3", col_axis=0)
        go("D10.1", "two different axes", symmetric=True)
        go("D10.1", "2 elements, not 3", row_map=array("uint32", [0, 1]))
        go("D10.1", "repeated", row_map=array("uint32", [0, 1, 1]))
        go("D10.1", "out of range", row_map=array("uint32", [0, 1, 3]))
        go("D10.1", "missing", row_map=array("uint32", [0, 1, None]))
        go("D10.1", "has type", row_map=array("int32", [0, 1, 2]))
        go("D10.1", "logical type", row_map=array("uint32", [0, 1, 2], "ref",
                                                 axis=0))
        dense = {"layout": "dense"}
        go("D10.3", "elements, not 12", kw=dense, chunk={"values": [1] * 11})
        go("D10.3", "indices or offsets", kw=dense, chunk={"indices": []})
        go("D10.3", "has no rows", kw={"max_entries": 1},
           chunk={"row_count": 0})
        m = self.with_axis()
        x = mx.make_matrix("m", 0, 1, [[1] * 4] * 3, "int8")
        m["matrices"] = [x, x]
        self.refuse(m, "D10.1", "repeated")

    def test_sparse_zero_kinds(self):
        """A stored zero is a missing cell; so a writer does not store any."""
        for t, one, zero in (("float64", 1.0, 0.0), ("float32", 1.0, 0.0),
                             ("bool", True, False), ("uint16", 1, 0)):
            m = self.with_axis()
            x = mx.make_matrix("m", 0, 1, [[one] * 4] * 3, t, layout="sparse")
            m["matrices"] = [x]
            x["chunks"][0]["values"][11] = zero
            with self.assertRaisesRegex(mx.MoxiError, "would be missing"):
                mx.dumps(m)
            x["chunks"][0]["values"][11] = None
            data = mx.dumps(m)
            back = mx.loads(data)["matrices"][0]
            self.assertEqual(mx.matrix_cells(back)[2], [one] * 3 + [None])
            r = mx._Reader(data, 1 << 24, None, None)
            r.read_model()
            a = r.arrays[r.tables[CHUNK][0][2]]
            self.assertEqual((a.data[11], a.null_count), (zero, 0))
            if t.startswith("float"):       # but this one is a value
                x["chunks"][0]["values"][11] = -0.0
                back = mx.loads(mx.dumps(m))["matrices"][0]
                v = mx.matrix_cells(back)[2][3]
                self.assertEqual((v, math.copysign(1, v)), (0, -1))
        x = mx.make_matrix("m", 0, 1, [[0] * 4] * 3, "int8", layout="sparse",
                           implicit_missing=True)
        x["chunks"][0]["values"][1] = None
        m["matrices"] = [x]
        with self.assertRaisesRegex(mx.MoxiError, "a missing cell cannot"):
            mx.dumps(m)

    def test_symmetric(self):
        m = base(3)
        x = mx.make_matrix("m", 0, 0, [[1, 0, 0], [0, 1, 0], [0, 0, 1]],
                           "int8", layout="sparse", symmetric=True)
        x["chunks"][0]["indices"] = [1, 1, 2]
        m["matrices"] = [x]
        self.refuse(m, "D10.2", "above the diagonal")
        m = base(3)
        for rm, cm in ((None, [0, 1, 2]), ([0, 1, 2], None),
                       ([0, 1, 2], [0, 2, 1])):
            x = mx.make_matrix("m", 0, 0, [[1] * 3] * 3, "int8",
                               symmetric=True, layout="dense",
                               row_map=rm and array("uint32", rm),
                               col_map=cm and array("uint32", cm))
            m["matrices"] = [x]
            self.refuse(m, "D10.1", "different maps")

    def test_matrix_records(self):
        cells = [[1, 0, 0, 2], [0] * 4, [0, 3, 0, 4]]
        m = self.with_axis()
        m["matrices"] = [mx.make_matrix("m", 0, 1, cells, "int8",
                                        layout="sparse", max_entries=2)]
        cases = [
            (MATRIX, 0, 32, "Q", 5, "D10.1", "n_stored"),
            (MATRIX, 0, 40, "I", 1, "D10.1", "first_chunk is 1, not 0"),
            (MATRIX, 0, 44, "I", 3, "D10.3", "outside the CHUNK"),
            (MATRIX, 0, 44, "I", 1, "D10.3", "cover 2 of 3"),
            (MATRIX, 0, 48, "B", 3, "D10.3", "has type int8"),
            (MATRIX, 0, 48, "B", 12, "D10.1", "elem_type"),
            (MATRIX, 0, 48, "B", 20, "D1", "elem_type: unknown code"),
            (MATRIX, 0, 48, "B", 0, "D1", "never valid"),
            (MATRIX, 0, 49, "B", 0, "D10.3", "a dense chunk has"),
            (MATRIX, 0, 49, "B", 2, "D10.1", "dense, but"),
            (MATRIX, 0, 49, "B", 1 | 8, "D10.1", "must be zero"),
            (MATRIX, 0, 49, "B", 1 | 128, "D10.1", "must be zero"),
            (CHUNK, 0, 0, "Q", 1, "D10.3", "row_start"),
            (CHUNK, 1, 0, "Q", 1, "D10.3", "row_start"),
            (CHUNK, 0, 16, "I", 99, "D10.3", "no ARRAY"),
        ]
        for table, i, at, fmt, v, section, text in cases:
            p = Patch(m)
            p.set(table, i, at, fmt, v)
            with self.subTest(table=table, at=at, v=v):
                self.bad(p.done(), section, text)

    def test_index_width(self):
        """Column numbers are uint32, whatever fits."""
        m = base(2)
        m["matrices"] = [mx.make_matrix("m", 0, 0, [[1, 0], [0, 1]], "int8",
                                        layout="sparse")]
        p = Patch(m)
        p.set(ARRAY, p.get(CHUNK, 0, 20, "I"), 0, "B", 4)
        self.bad(p.done(), "D10.3", "has type int32")

    def test_trees(self):
        def go(section, text, parent, n=3, **kw):
            m = base(n)
            m["trees"] = [tree(parent, **kw)]
            self.refuse(m, section, text)
        f64 = "float64"
        go("D11.2", "node 1 has parent 2", [3, 2, 3, 4])       # parent is a tip
        go("D11.2", "has parent 9", [3, 3, 9, 4])              # out of range
        go("D11.2", "node 3 has parent 3", [3, 3, 3, 3])       # self
        go("D11.2", "node 4 has parent 3", [3, 3, 4, 4, 3])    # backwards
        go("D11.2", "not the last", [3, 3, 4, 5, 5])           # two roots
        go("D11.2", "no children", [4, 4, 4, 4, 5])
        go("D11.2", "less than the axis", [2, 2])
        go("D11.1", "empty", [3, 3, 3, 4], name="")
        go("D11.1", "no AXIS", [3, 3, 3, 4], ax=5)
        go("D11.3", "branch length", [3, 3, 4, 4],
           length=array(f64, [1, 1, 1, 0]))
        go("D11.3", "elements", [3, 3, 3, 4], length=array(f64, [1, 1, 1]))
        go("D11.3", "has type", [3, 3, 3, 4], length=array("float32", [1] * 4))
        go("D11.3", "has type", [3, 3, 3, 4], support=array("float32", [1]))
        go("D11.3", "has type", [3, 3, 3, 4], length=array("int8", [1] * 4))
        go("D11.3", "elements", [3, 3, 3, 4], label=array("string", []))
        go("D11.3", "has type", [3, 3, 3, 4], support=array("string", ["1"]))
        m = base(3)
        m["trees"] = [tree([3, 3, 3, 4])] * 2
        self.refuse(m, "D11.1", "repeated")
        m["trees"] = [tree([3, 3, None, 4])]
        self.refuse(m, "D11.2", "missing")
        m["trees"][0]["parent"] = array("uint64", [3, 3, 3, NONE])
        self.refuse(m, "D11.2", "has type uint64")

    def test_hierarchies(self):
        def go(text, levels, name="h", ax=0):
            m = base(3)
            m["axes"].append(axis("f", 3))
            m["fields"] = [
                field("a", array("string", ["x", None, "y"])),
                field("n", array("int8", [1, 2, 3])),
                field("e", array("string", ["x", "", None])),
                field("d", array("int32", [1, 2, 3], "date")),
                field("o", array("string", ["x", "y", "z"]), owner=1)]
            m["hierarchies"] = [{"name": name, "axis": ax, "levels": [
                {"field": f, "confidence": c} for f, c in levels]}]
            self.refuse(m, "D12", text)
        go("no levels", [])
        go("empty", [(0, None)], name="")
        go("no AXIS", [(0, None)], ax=9)
        go("neither", [(1, None)])
        go("repeated", [(0, None), (0, None)])
        go("does not belong", [(4, None)])
        go("does not belong", [(0, 4)])
        go("not numeric", [(0, 0)])
        go("not numeric", [(0, 3)])
        go("no FIELD", [(77, None)])
        go("empty string", [(2, None)])
        m = base(1, fields=[field("a", array("string", ["x"]))])
        h = {"name": "h", "axis": 0, "levels": [{"field": 0,
                                                 "confidence": None}]}
        m["hierarchies"] = [h, h]
        self.refuse(m, "D12", "repeated")
        m["hierarchies"] = [h]
        p = Patch(m)
        p.set(HIERARCHY, 0, 8, "I", 2)
        self.bad(p.done(), "D12", "outside the LEVEL")

    def test_attributes(self):
        one = array("int8", [1])
        a, b = attr("x:a", one), attr("x:b", one)
        self.refuse(base(1, attributes=[a, a]), "D13", "repeated")
        self.refuse(base(1, attributes=[b, a]), "D13", "sorted")
        self.refuse(base(1, attributes=[attr("x:a", one, "axis"), a]), "D13",
                    "sorted")
        for key, why in (("", "empty"), ("x:a\n", "control"),
                         ("\t", "control"), ("a\x7fb", "control")):
            with self.subTest(key=key):
                self.refuse(base(1, attributes=[attr(key, one)]), "D13", why)
        free = sorted(("X:a", "x:", ":a", "x:a:b", "x a", "1x", "x", "X", " ",
                       "x:" + E_ACUTE, "Title", "a/b=c (d) [e]"),
                      key=str.encode)
        m = self.rt(identified(base(1, attributes=[
            attr(key, array("int8", [1])) for key in free])))
        self.assertTrue(set(free) < {t["key"] for t in m["attributes"]})
        self.refuse(base(1, attributes=[attr("x:a", array("int8", []))]),
                    "D13", "scalar")
        self.refuse(base(1, attributes=[attr("x:a", one, "tree")]), "D13",
                    "no TREE")
        self.refuse(base(1, attributes=[attr("x:a", one, "file", 1)]), "D13",
                    "not 0")
        self.refuse(base(1, attributes=[attr("x:a", one, "history")]), "D9.2",
                    "owned")

    def test_registered_keys(self):
        """Neither the reader nor the writer takes a registered key of another
        type."""
        num, text = array("int8", [1]), array("string", ["a"])
        when = array("int64", [0], "datetime")
        values = {
            "string": text, "enum": array("uint8", [0], "enum", levels=["a"]),
            "bool": array("bool", [True]), "int8": num,
            "uint64": array("uint64", [1]), "float32": array("float32", [1.5]),
            "float64": array("float64", [1.5]), "datetime": when,
            "date": array("int32", [0], "date"),
            "ref": array("uint32", [0], "ref", axis=0),
            "list": array("list", [1], child=array("string", ["a"]))}
        fits = {"string": ("string",), "string*": ("string",),
                "number": ("int8", "uint64", "float32", "float64"),
                "datetime": ("datetime",),
                "date or datetime": ("date", "datetime")}
        for kind, keys in mx.REGISTERED.items():
            for key, want in keys.items():
                for name, v in values.items():
                    for scalar in (True, False):
                        # `a` is also the name of a matrix and of a field.
                        m = base(1, fields=[field("a", values["enum"])])
                        m["matrices"] = [mx.make_matrix("a", 0, 0, [[1]],
                                                        "int8")]
                        m["trees"] = [tree([1, 2])]
                        m["hierarchies"] = [{"name": "h", "axis": 0, "levels": [
                            {"field": 0, "confidence": None}]}]
                        if key == "derived_from" and name == "string":
                            v = array("string", [HASH])
                        t = attr(key, v, kind, scalar=scalar)
                        m["attributes"] = sorted(
                            [a for a in m["attributes"] + [t]
                             if a is t or a["key"] != key],
                            key=lambda a: (a["owner_type"] != "file", a["key"]))
                        with self.subTest(kind=kind, key=key, value=name,
                                          scalar=scalar):
                            if name in fits[want] and \
                                    scalar != want.endswith("*"):
                                self.rt(m)
                            else:
                                self.refuse(m, "D13.1", repr(key))
        # A value that is missing has a type, too.
        m = base(1)
        for v, good in ((array("string", [None]), True),
                        (array("bool", [None]), False)):
            m["attributes"] = [*identity(), attr("title", v)]
            if good:
                self.rt(m)
            else:
                self.refuse(m, "D13.1", "'title'")
        # On an owner of another kind the key is the user's.
        m["attributes"] = [*identity(), attr("title", num, "axis"),
                           attr("unit", num, "axis")]
        self.rt(m)
        # Only by case is a warning.
        warnings = []
        m["attributes"] = [attr("Title", num), *identity()]
        mx.loads(mx.dumps(m), warnings=warnings)
        self.assertEqual(len(warnings), 1, warnings)
        self.assertIn("only by case", str(warnings[0]))

    def test_run_date_field(self):
        day = array("int32", [5, None], "date")
        when = array("int64", [5, None], "datetime")
        for owner in ("matrix_rows", "matrix_cols"):
            m = base(2, fields=[field("run_date", day, owner, 1)])
            m["matrices"] = [mx.make_matrix(n, 0, 0, [[1, 2], [3, 4]], "int8")
                             for n in "ab"]
            one = array("int32", [1], "date")
            m["attributes"].append(attr("run_date", one, "matrix", 0))
            self.rt(m)
            m["fields"][0]["values"] = when
            self.rt(m)
            m["attributes"][-1]["owner"] = 1
            self.refuse(m, "D15.4", "both")
            # Whatever its value
            m["attributes"][-1]["value"] = array("int32", [None], "date")
            self.refuse(m, "D15.4", "both")
            m["attributes"].pop()
            m["fields"][0]["values"] = array("string", ["2026-12-01", None])
            self.refuse(m, "D15.4", "date or datetime")
        # On an axis the name has no special meaning.
        self.rt(base(1, fields=[field("run_date", array("int8", [1]))]))

    def test_identifier(self):
        for text in ("P-1 " + KANJI, None):
            m = base(1)
            m["attributes"].append(attr("identifier", array("string",
                                                            [text])))
            self.rt(m)
        m["attributes"][-1]["value"]["data"] = [""]
        self.refuse(m, "D15.5", "'identifier' is empty")
        # It is never generated.
        self.assertNotIn("identifier", [
            a["key"] for a in mx.loads(mx.dumps(base(1)))["attributes"]])

    def test_derived_from(self):
        m = base(1)
        m["attributes"].insert(0, attr("derived_from", array(
            "string", [HASH, "0" * 64]), scalar=False))
        self.rt(m)
        for bad in (["x"], [None], [HASH, HASH.upper()], [HASH[:-1]],
                    [HASH + "0"], [HASH + "\n"],
                    ["0f8fad5b-d9cb-469f-a165-70867728950e"]):
            m = base(1)
            m["attributes"].insert(0, attr("derived_from", array(
                "string", bad), scalar=False))
            self.refuse_build(m, "D16.6", "derived_from")
            warnings = []
            mx.loads(mx._build(m), warnings=warnings)
            self.assertEqual(len(warnings), 1, warnings)

    def test_default_matrix(self):
        def model(names, *attributes):
            m = base(2, attributes=list(attributes))
            m["matrices"] = [mx.make_matrix(n, 0, 0, [[1, 2], [3, 4]], "int8")
                             for n in names]
            return identified(m)
        text = array("string", ["b"])
        m = self.rt(model("ab", attr("default", text)))
        self.assertEqual(mx.default_matrix(m)["name"], "b")
        self.assertEqual(mx.default_matrix(model("a"))["name"], "a")
        for names in ("", "ab"):
            with self.assertRaises(MoxiError) as e:
                mx.default_matrix(model(names))
            self.assertEqual(e.exception.section, "D17.4")
        self.refuse(model("a", attr("default", text)), "D15.2", "no matrix")
        self.refuse(model("", attr("default", text)), "D15.2", "no matrix")
        self.refuse(model("ab", attr("default", array("string", [None]))),
                    "D15.2")
        # The key means nothing special on another object.
        mx.loads(mx._build(model("ab", attr("default", array("int8", [1]),
                                            "axis"))))

    def test_generated_identity(self):
        m = base(1, attributes=[
            attr("comment", array("string", ["c"])),
            attr("title", array("string", ["t"])),
            attr("x:y", array("int8", [1])),
            attr("description", array("string", ["d"]), "axis")])
        before = copy.deepcopy(m)
        seen = set()
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "x.moxi")
            for _ in range(3):
                start = time.time_ns() // 1000
                full = mx.write(m, path)
                end = time.time_ns() // 1000
                self.assertEqual(m, before)
                self.assertEqual(mx.read(path, canonical=True), full)
                self.assertEqual([a["key"] for a in full["attributes"]], [
                    "comment", "file_writer", "file_written", "title", "x:y",
                    "description"])
                writer, written = (
                    full["attributes"][i]["value"]["data"][0] for i in (1, 2))
                self.assertTrue(start <= written <= end)
                self.assertRegex(writer, r"^moxiref \d+\.\d+$")
                self.assertEqual(list(full)[:2], ["version", "sha256"])
                with open(path, "rb") as f:
                    data = f.read()
                self.assertEqual(mx.file_sha256(data), full["sha256"])
                seen.add(full["sha256"])
                # A model as written gives the same bytes, and so does one
                # with another hash, which is ignored.
                self.assertEqual(mx.dumps(full), data)
                self.assertEqual(mx.dumps({**full, "sha256": HASH}), data)
                self.assertNotEqual(mx.loads(mx.dumps(full, codec="none"))
                                    ["sha256"], full["sha256"])
                time.sleep(0.02)
        self.assertEqual(len(seen), 3)

    def test_supplied_identity_is_kept(self):
        fixed = identity()
        for bits in range(4):
            kept = [a for i, a in enumerate(fixed) if bits >> i & 1]
            back = mx.loads(mx.dumps(base(1, attributes=kept)))
            self.assertEqual([a["key"] for a in back["attributes"]],
                             ["file_writer", "file_written"])
            for i, a in enumerate(fixed):
                self.assertEqual(back["attributes"][i] == a,
                                 bool(bits >> i & 1), (bits, a["key"]))
        # The same key on another object does not count.
        m = base(1, attributes=[identity()[0], attr("file_written", array(
            "int64", [1], "datetime"), "axis")])
        self.bad(mx._build(m), "D15.1", "no attribute 'file_written'")

    def test_derive(self):
        def found(model):
            return {a["key"]: a["value"]["data"] for a in model["attributes"]
                    if a["owner_type"] == "file"}
        author = attr("file_author", array("string", ["A"]), scalar=False)
        owner = attr("data_owner", array("string", ["O"]), scalar=False)
        start = base(1)
        ident = attr("identifier", array("string", ["D"]))
        start["attributes"][:0] = [owner, author]
        start["attributes"].append(ident)
        parent = mx.loads(mx.dumps(start))
        child = copy.deepcopy(parent)
        child["axes"][0]["ids"] = ["other"]
        # An attribute of another object with one of the keys stays.
        extra = attr("file_writer", array("string", ["x"]), "axis")
        child["attributes"].append(extra)
        before = copy.deepcopy((parent, child))
        made = mx.derive(parent, child)
        self.assertEqual((parent, child), before)
        self.assertNotIn("sha256", made)
        self.assertEqual([a["key"] for a in made["attributes"]],
                         ["data_owner", "derived_from", "identifier",
                          "file_writer"])
        self.assertEqual(made["attributes"][0], owner)
        self.assertEqual(made["attributes"][2], ident)
        self.assertEqual(made["attributes"][-1], extra)
        self.assertEqual(made["axes"], child["axes"])
        child["attributes"].pop()
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "x.moxi")
            first = mx.write(mx.derive(parent, child), path)
            self.assertEqual(mx.read(path), first)
        got = found(first)
        self.assertEqual(got["derived_from"], [parent["sha256"]])
        self.assertEqual(got["file_writer"], [mx.WRITER])
        self.assertNotEqual(got["file_written"], [10**15])
        self.assertNotEqual(first["sha256"], parent["sha256"])
        # An author that differs from the parent's is new.
        child["attributes"][1]["value"]["data"] = ["B"]
        self.assertEqual(found(mx.derive(parent, child))["file_author"], ["B"])
        # The next generation lists its direct parent only.
        second = mx.loads(mx.dumps(mx.derive(first, first)))
        self.assertEqual(found(second)["derived_from"], [first["sha256"]])
        # Several parents, each once
        merged = mx.derive([second, parent, second], first)
        self.assertEqual(found(merged)["derived_from"],
                         [second["sha256"], parent["sha256"]])
        mx.dumps(merged)
        for bad, section in (([], "U4.5"), (base(1), "F4.1"),
                             ([parent, base(1)], "F4.1"),
                             ({**parent, "sha256": "x"}, "F4.1")):
            with self.assertRaises(MoxiError) as e:
                mx.derive(bad, child)
            self.assertEqual(e.exception.section, section)

    def test_bad_identity(self):
        for i, a in enumerate(identity()):
            left = identity()
            del left[i]
            self.bad(mx._build(base(1, attributes=left)), "D15.1",
                     "no attribute %r" % a["key"])
        self.bad(mx._build(base(1, attributes=[])), "D15.1")

        def go(key, value, scalar=True, section="D13.1"):
            m = base(1)
            for a in m["attributes"]:
                if a["key"] == key:
                    a.update(value=value, scalar=scalar)
            with self.subTest(key=key, value=value, scalar=scalar):
                self.refuse(m, section, repr(key))
        for text in ("", None):
            go("file_writer", array("string", [text]), section="D15.1")
        go("file_writer", array("string", ["a"]), scalar=False)
        go("file_writer", array("int8", [1]))
        go("file_written", array("int64", [None], "datetime"), section="D15.1")
        go("file_written", array("int64", [0], "datetime"), scalar=False)
        go("file_written", array("int64", [0]))
        go("file_written", array("int32", [0], "date"))
        go("file_written", array("string", ["2026-12-23T00:00:00Z"]))

    def test_unknown_flags(self):
        # those of a matrix are in test_matrix_records: another bit is invalid
        for table, at, fmt in ((TREE, 4, "I"), (ATTR, 1, "B")):
            for bit in (1, 8 * struct.calcsize(fmt) - 1):
                p = Patch(full_model())
                p.set(table, 0, at, fmt, p.get(table, 0, at, fmt) | 1 << bit)
                self.bad(p.done(), "D1", "unknown flag", MoxiUnsupported)
        p = Patch(full_model())
        p.entry(ATTR, 2, "H", 3)
        self.bad(p.done(), "D1", "unknown flag", MoxiUnsupported)

    def fewer(self, p, table, n):
        """Keep the first n records of a table, and their names in NAMES."""
        _, _, size, off = p.tables[NAMES]
        order = (AXIS, FIELD, MATRIX, TREE, HIERARCHY, ATTR)
        names = bytes(p.buf[off:off + size]).split(b"\0")[:-1]
        before = sum(p.tables[t][2] for t in order[:order.index(table)])
        del names[before + n:before + p.tables[table][2]]
        raw = b"".join(x + b"\0" for x in names)
        p.buf[off:off + len(raw)] = raw
        p.entry(NAMES, 8, "Q", len(raw)).entry(table, 8, "Q", n)

    def test_running_numbers(self):
        """first_chunk and first_level, also for a matrix without chunks."""
        m = base(2)
        x = mx.make_matrix("a", 0, 0, [[1, 2], [3, 4]], "int8", max_entries=1)
        none = mx.make_matrix("b", 0, 0, [], "int8", n_cols=2,
                              row_map=array("uint32", []))
        m["matrices"] = [x, none, {**x, "name": "c"}, {**none, "name": "d"}]
        self.rt(m)
        p = Patch(m)
        self.assertEqual([p.get(MATRIX, i, 40, "I") for i in range(4)],
                         [0, 2, 2, 4])
        for i in (1, 3):
            for v in (0, NONE):
                p = Patch(m)
                p.set(MATRIX, i, 40, "I", v)
                self.bad(p.done(), "D10.1", "first_chunk")
        # chunks that no matrix owns: the last two matrices are cut off
        p = Patch(m)
        self.fewer(p, MATRIX, 2)
        self.bad(p.done(), "D10.1", "the CHUNK table has 4 records")
        m = base(1, fields=[field("a", array("string", ["x"]))])
        lv = [{"field": 0, "confidence": None}]
        m["hierarchies"] = [{"name": n, "axis": 0, "levels": lv} for n in "ab"]
        self.rt(m)
        p = Patch(m)
        p.set(HIERARCHY, 1, 4, "I", 0)
        self.bad(p.done(), "D12", "first_level")
        p = Patch(m)
        self.fewer(p, HIERARCHY, 1)
        p.set(LEVEL, 1, 0, "I", 0x7FFFFFF0)
        self.bad(p.done(), "D12", "the LEVEL table has 2 records")

    def test_random_directory_damage(self):
        """No input makes the reader raise anything but MoxiError."""
        rnd = random.Random(3)
        for _ in range(3000):
            p = Patch(full_model()) if _ == 0 else copy.copy(q)
            if _ == 0:
                q = copy.copy(p)
                clean = bytes(p.buf)
            p.buf = bytearray(clean)
            for _k in range(rnd.randint(1, 3)):
                at = rnd.randrange(p.dir, p.dir + p.dir_size)
                p.buf[at] = rnd.choice((0, 1, 2, 8, 0x7F, 0xFF,
                                        rnd.randrange(256)))
            try:
                mx.loads(p.done(), max_decoded_size=1 << 20)
            except MoxiError:
                pass


class TestCanonical(Base):
    def test_block_order(self):
        p = Patch(base(1, fields=[field("a", array("int8", [1])),
                                  field("b", array("int8", [2]))]))
        i, j = p.get(ARRAY, 1, 8, "I"), p.get(ARRAY, 2, 8, "I")
        x, y = p.block(i)[0], p.block(j)[0]
        p.set(BLOCK, i, 0, "Q", y).set(BLOCK, j, 0, "Q", x)
        data = p.done()
        mx.loads(data)
        with self.assertRaises(MoxiError) as e:
            mx.loads(data, canonical=True)
        self.assertEqual(e.exception.section, "D16.1")

    def test_unused_records(self):
        """Allowed, but no writer leaves arrays and blocks that nothing refers
        to."""
        p = Patch(base(2, fields=[field(
            "a", array("int8", [1, None]), reason=array(
                "uint8", [None, 0], "enum", levels=["r"]))]))
        p.set(FIELD, 0, 12, "I", NONE)                  # the reasons
        q = Patch(base(2, fields=[field("a", array("int8", [1, None]))]))
        v = q.get(ARRAY, 1, 4, "I")                     # the validity bitmap
        q.set(ARRAY, 1, 4, "I", NONE).set(ARRAY, 1, 32, "Q", 0)
        for x, text in ((p, "array 2"), (q, "block %d" % v)):
            mx.loads(x.done())
            with self.assertRaises(MoxiError) as e:
                mx.loads(x.done(), canonical=True)
            self.assertIn(text, str(e.exception))


class TestCorpus(Base):
    """The files of section D20."""

    def test_files_are_up_to_date(self):
        """build() has also checked the results and sections."""
        new, old = make_corpus.build(), make_corpus.existing()
        self.assertEqual(sorted(new), sorted(old))
        for path in new:
            self.assertEqual(new[path], old[path], path)

    def test_valid_files_use_everything(self):
        used, desc = set(), []
        for path, data in make_corpus.existing().items():
            if not path.startswith("valid/") or path.endswith(".json"):
                continue
            r = mx._Reader(data, 1 << 24, None, None)
            m = r.read_model()
            r.verify()
            desc += [r.dir_desc, *r.tables[BLOCK]]
            for a in r.arrays:
                used |= {a.type, a.logical, "ordered" if a.ordered else None}
            for x in m["axes"]:
                used.add(("feature", x["feature"]))
            for x in m["fields"] + m["attributes"]:
                used.add((x["owner_type"], "scalar" in x, x.get("scalar")))
            for x in m["matrices"]:
                used.add((x["elem_type"], x["layout"]))
                used.add((x["symmetric"], x["layout"]))
                used.add((x["elem_type"], x["implicit_missing"]))
                used.add(("implicit", x["symmetric"], x["implicit_missing"]))
            for x in m["trees"]:
                used.add(("rooted", x["rooted"]))
        elem = [t for t in mx.TYPE_CODES if mx.TYPE_CODES[t] <= 11]
        want = {*mx.TYPE_CODES, *mx.LOGICAL_CODES, "ordered",
                ("feature", True), ("feature", False),
                *((t, y) for t in elem for y in mx.LAYOUTS),
                *((s, y) for s in (True, False) for y in mx.LAYOUTS),
                *((t, True) for t in elem), ("implicit", True, True),
                *((o, False, None) for o in mx.FIELD_OWNERS),
                *((o, True, True) for o in mx.ATTR_OWNERS),
                ("file", True, False), ("rooted", True), ("rooted", False)}
        self.assertEqual(want - used, set())
        self.assertEqual({(d[4], d[5]) for d in desc},
                         {(c, f) for c in range(2) for f in range(3)})
        self.assertEqual({d[6] for d in desc}, {1, 2, 4, 8})


class TestCommandLine(Base):
    def run_cli(self, *args):
        return subprocess.run([sys.executable, os.path.join(HERE,
                                                            "moxiref.py"),
                               *args], capture_output=True)

    def test_check_and_dump(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "x.moxi")
            full = mx.write(full_model(), path)
            r = self.run_cli("check", "--canonical", path)
            self.assertEqual((r.returncode, r.stderr), (0, b""))
            r = self.run_cli("dump", path)
            self.assertEqual(r.returncode, 0)
            self.assertEqual(r.stdout.decode("utf-8"),
                             mx.to_json(full))
            self.assertNotIn(b"\r", r.stdout)
            self.assertIn(b'\n  "sha256": "%s",\n' % full["sha256"].encode(),
                          r.stdout)
            with open(path, "r+b") as f:
                f.seek(12)
                f.write(b"x")
            for command in ("check", "dump"):
                r = self.run_cli(command, path)
                self.assertEqual((r.returncode, r.stdout), (1, b""))
                self.assertIn(b"section D4.1", r.stderr)
                r = self.run_cli(command, "--no-verify", path)
                self.assertEqual(r.returncode, 0)
            with open(path, "r+b") as f:
                f.write(b"x")
            for command in ("check", "dump"):
                r = self.run_cli(command, path)
                self.assertEqual((r.returncode, r.stdout), (1, b""))
                self.assertIn(b"section D3", r.stderr)
            self.assertEqual(self.run_cli("check", path + "?").returncode, 1)

    def test_json_layout(self):
        m = base(2, attributes=[], fields=[
            field("x", array("float64", [math.nan, -math.inf])),
            field("y", array("list", [None, 1], child=array(
                "uint8", [0], "enum", levels=['a"\n'])))])
        m["sha256"] = HASH      # the order of the keys comes from the layout
        self.assertEqual(mx.to_json(m), """\
{
  "version": [0,3],
  "sha256": \
"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
  "axes": [
    {
      "name": "samples",
      "feature": false,
      "ids": ["S0","S1"]
    }
  ],
  "fields": [
    {
      "name": "x",
      "owner_type": "axis",
      "owner": 0,
      "values": {
        "type": "float64",
        "logical": "none",
        "data": ["NaN","-Infinity"]
      },
      "reason": null
    },
    {
      "name": "y",
      "owner_type": "axis",
      "owner": 0,
      "values": {
        "type": "list",
        "logical": "none",
        "data": [null,1],
        "child": {
          "type": "uint8",
          "logical": "enum",
          "ordered": false,
          "levels": ["a\\"\\u000a"],
          "data": [0]
        }
      },
      "reason": null
    }
  ],
  "matrices": [],
  "trees": [],
  "hierarchies": [],
  "attributes": []
}
""")

    def test_float_text(self):
        for v, text in ((0.1, "0.10000000000000001"), (5.0, "5"),
                        (-0.0, "-0"), (1e300, "1.0000000000000001e+300"),
                        (5e-324, "4.9406564584124654e-324"),
                        (1e16, "10000000000000000"), (1e17, "1e+17")):
            self.assertEqual(mx._scalar_json(v), text)


if __name__ == "__main__":
    unittest.main()
