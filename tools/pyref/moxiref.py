"""Independent pure-Python reader and writer for the moxi file format, 0.3.

Written from the specification in spec/ alone, as a cross-check of the C library.
Its sections are F of file-format.md, D of development.md and U of
standard-usage.md.
See README.md for the model schema and the JSON layout printed by "dump".

    python moxiref.py check [--canonical] [--no-verify] FILE
    python moxiref.py dump [--no-verify] FILE
"""

import hashlib
import math
import re
import struct
import sys
import time
import unicodedata
import zlib
from itertools import accumulate

__all__ = ["MoxiError", "MoxiUnsupported", "MoxiLimit", "read", "write",
           "loads", "dumps",
           "to_json", "array", "make_matrix", "matrix_cells",
           "default_matrix", "axis_key", "complete", "derive",
           "file_sha256"]

VERSION = (0, 3)
WRITER = "moxiref 0.3"          # the default `file_writer`
MAGIC = b"\x89MOXI\r\n\x1a\n"
END_MAGIC = b"\x89MOXIEND"
NONE = 0xFFFFFFFF
HEADER_SIZE = 16
TRAILER_SIZE = 80
MAGIC_AT = 40                  # the end magic in the trailer
HASH_SIZE = 32                 # the hash is the end of the file
MAX_ENTRIES = (1 << 32) - 2    # of an axis, or nodes of a tree (D8.1, D11.2)
MAX_WINDOW = 1 << 27
DEFAULT_LIMIT = 1 << 31        # default for max_decoded_size (section D17.2)
DEFAULT_RATIO = 1024           # and for max_total_size, per byte of the file
CHUNK_ENTRIES = 1 << 22

# name: (code, struct letter, width in bytes); section F7.2
_NUMERIC = {
    "int8": (2, "b", 1), "int16": (3, "h", 2),
    "int32": (4, "i", 4), "int64": (5, "q", 8),
    "uint8": (6, "B", 1), "uint16": (7, "H", 2),
    "uint32": (8, "I", 4), "uint64": (9, "Q", 8),
    "float32": (10, "f", 4), "float64": (11, "d", 8),
}
TYPE_CODES = {"bool": 1, "string": 12, "list": 13}
TYPE_CODES.update((k, v[0]) for k, v in _NUMERIC.items())
TYPE_NAMES = {v: k for k, v in TYPE_CODES.items()}
FLOATS = ("float32", "float64")

LOGICAL_CODES = {"none": 0, "enum": 1, "date": 2, "datetime": 3, "ref": 4}
LOGICAL_NAMES = {v: k for k, v in LOGICAL_CODES.items()}
LOGICAL_PHYSICAL = {
    "none": tuple(TYPE_CODES),
    "enum": ("uint8", "uint16", "uint32"),
    "date": ("int32",),
    "datetime": ("int64",),
    "ref": ("uint32",),
}

LAYOUTS = ("dense", "sparse")       # by bit 0 of the flags of a matrix
SPARSE, IMPLICIT_MISSING, SYMMETRIC = 1, 2, 4
OWNER_CODES = {"file": 0, "axis": 1, "field": 2, "matrix": 3, "tree": 4,
               "hierarchy": 5, "matrix_rows": 6, "matrix_cols": 7,
               "history": 8}
OWNER_NAMES = {v: k for k, v in OWNER_CODES.items()}
FIELD_OWNERS = ("axis", "matrix_rows", "matrix_cols", "history")
ATTR_OWNERS = ("file", "axis", "field", "matrix", "tree", "hierarchy")

T_NAMES, T_BLOCK, T_ARRAY, T_AXIS, T_FIELD, T_MATRIX, T_CHUNK, T_TREE, \
    T_HIERARCHY, T_LEVEL, T_ATTR = range(1, 12)

TABLE_NAMES = {1: "NAMES", 2: "BLOCK", 3: "ARRAY", 4: "AXIS", 5: "FIELD",
               6: "MATRIX", 7: "CHUNK", 8: "TREE", 9: "HIERARCHY",
               10: "LEVEL", 11: "ATTR"}
NAMED = (T_AXIS, T_FIELD, T_MATRIX, T_TREE, T_HIERARCHY, T_ATTR)  # section F6.3

# Record layouts. Reserved bytes are read too, so that check can report them.
S_BLOCK = struct.Struct("<QQQIBBBB")
S_RECORD = {
    T_BLOCK: S_BLOCK,
    T_ARRAY: struct.Struct("<BBHIIIIIQQ"),
    T_AXIS: struct.Struct("<B3sIQ"),
    T_FIELD: struct.Struct("<B3sIII"),
    T_MATRIX: struct.Struct("<IIIIQQQIIBB6s"),
    T_CHUNK: struct.Struct("<QQIIII"),
    T_TREE: struct.Struct("<IIQIIII"),
    T_HIERARCHY: struct.Struct("<IIII"),
    T_LEVEL: struct.Struct("<II"),
    T_ATTR: struct.Struct("<BB2sIII"),
}
S_TABLE = struct.Struct("<HHIQQ")

# Section U2. "string*" means "string, sequence".
REQUIRED = ("file_written", "file_writer")
STRUCTURAL = ("subject_key", "time_key", "batch_key")
REGISTERED = {
    "file": {
        "title": "string", "description": "string", "comment": "string",
        "data_owner": "string*", "identifier": "string",
        "data_license": "string", "data_citation": "string*",
        "file_written": "datetime", "file_writer": "string",
        "file_author": "string*", "derived_from": "string*",
        "default": "string", **dict.fromkeys(STRUCTURAL, "string")},
    "axis": {
        "description": "string", "feature_type": "string",
        "seq_meth": "string", "target_gene": "string",
        "target_subfragment": "string", "pcr_primers": "string",
        "lib_layout": "string", "method": "string",
        "computed_from": "string*", **dict.fromkeys(STRUCTURAL, "string")},
    "field": {
        "description": "string", "unit": "string", "ontology": "string",
        "tz": "string"},
    "matrix": {
        "description": "string", "value_type": "string", "unit": "string",
        "transform": "string", "normalization": "string", "depth": "number",
        "method": "string", "computed_from": "string*",
        "companion_of": "string",
        "companion_role": "string", "run_date": "date or datetime"},
    "tree": {
        "description": "string", "method": "string",
        "computed_from": "string*", "source": "string"},
    "hierarchy": {
        "description": "string", "source": "string", "version": "string",
        "classifier": "string"},
}
# Section U3.6. "string*" means "list of strings".
HISTORY_TYPES = {"time": "datetime", "tool": "string", "version": "string",
                 "action": "string", "parameters": "string",
                 "citations": "string*", "inputs": "string*",
                 "environment": "string", "duration": "number"}
_HASH = re.compile(r"[0-9a-f]{64}")          # text form, section F4.1
_CONTROL = re.compile(r"[\x00-\x1f\x7f]")


class MoxiError(Exception):
    """A file or a model breaks a rule. `section` is the section it is in."""

    def __init__(self, section, message):
        self.section = section
        super().__init__("section %s: %s" % (section, message))


class MoxiUnsupported(MoxiError):
    """A version, code, flag bit or critical table that this implementation
    does not know (section D1). A newer reader may read the file."""

    def __init__(self, message):
        super().__init__("D1", message)


class MoxiLimit(MoxiError):
    """The file decodes to more bytes than the caller allows (section D17.2)."""

    def __init__(self, message):
        super().__init__("D17.2", message)


def _need(ok, section, message, *args):
    if not ok:
        raise MoxiError(section, message % args if args else message)


def _flags(value, known, what):
    """Section D1: every flag bit is critical."""
    if value & ~known:
        raise MoxiUnsupported("%s: unknown flag bits 0x%x"
                              % (what, value & ~known))


def _known(code, table, what, zero_ok=False):
    """Section D1: an unknown code is unsupported, but 0 is invalid where it
    has no meaning."""
    _need(code != 0 or zero_ok, "D1", "%s: code 0 is never valid", what)
    if code not in table:
        raise MoxiUnsupported("%s: unknown code %d" % (what, code))
    return table[code]


def is_zero(v):
    """Section F10.2: are all bytes of a number zero? Not those of -0.0."""
    return v == 0 and not (type(v) is float and math.copysign(1, v) < 0)


def _wrong_type(want, a, scalar):
    """Section D13.1: does an attribute differ from its registered type?"""
    base = want.rstrip("*")
    if base == "number":
        ok = a["type"] in _NUMERIC and a["logical"] == "none"
    elif base == "string":
        ok = a["type"] == "string"
    else:
        ok = a["logical"] in base.split(" or ")
    return not ok or scalar == want.endswith("*")


def _wrong_column(want, a):
    """Section D14: does a column of the history differ from its registered
    type?"""
    if want.endswith("*"):
        return a["type"] != "list" or a["child"]["type"] != "string"
    return _wrong_type(want, a, True)


def _compute_hash(buf):
    """Section F4.1: the digest that belongs at the end of this complete file.
    What is there now does not matter."""
    return hashlib.sha256(memoryview(buf)[:-HASH_SIZE]).digest()


def _align8(n):
    return (n + 7) & ~7


# ---------------------------------------------------------------------------
# zstd
# ---------------------------------------------------------------------------

try:
    from compression import zstd as _zstd          # Python 3.14+
    _ZSTD_STDLIB = True
except ImportError:
    _ZSTD_STDLIB = False
    try:
        import zstandard as _zstd
    except ImportError:
        _zstd = None


def _need_zstd():
    if _zstd is None:
        raise RuntimeError("zstd support needs Python 3.14 or the "
                           "'zstandard' package")


def _zstd_compress(data, level):
    _need_zstd()
    if _ZSTD_STDLIB:
        p = _zstd.CompressionParameter
        return _zstd.compress(data, options={
            p.compression_level: level, p.content_size_flag: 1})
    return _zstd.ZstdCompressor(level=level,
                                write_content_size=True).compress(data)


def _zstd_frame(buf):
    """Walk one Zstandard frame (RFC 8878, section 3.1.1).

    Returns (frame length, window size, dictionary id, content size or None).
    Raises ValueError when the frame is malformed.
    """
    def take(pos, n):
        if pos + n > len(buf):
            raise ValueError("frame is cut short")
        return int.from_bytes(buf[pos:pos + n], "little"), pos + n

    magic, pos = take(0, 4)
    if magic != 0xFD2FB528:
        raise ValueError("not a Zstandard frame")
    desc, pos = take(pos, 1)
    if desc & 0x08:
        raise ValueError("reserved frame header bit is set")
    single = bool(desc & 0x20)
    window = None
    if not single:
        w, pos = take(pos, 1)
        base = 1 << (10 + (w >> 3))
        window = base + (base >> 3) * (w & 7)
    dict_id, pos = take(pos, (0, 1, 2, 4)[desc & 3])
    fcs_size = (1 if single else 0, 2, 4, 8)[desc >> 6]
    content = None
    if fcs_size:
        content, pos = take(pos, fcs_size)
        if fcs_size == 2:
            content += 256
    if single:
        window = content
    last = 0
    while not last:
        head, pos = take(pos, 3)
        last, kind, size = head & 1, (head >> 1) & 3, head >> 3
        if kind == 3:
            raise ValueError("reserved block type")
        _, pos = take(pos, 1 if kind == 1 else size)
    if desc & 0x04:
        _, pos = take(pos, 4)
    return pos, window, dict_id, content


def _zstd_decompress(data, size):
    """Decode one frame, producing at most size + 1 bytes."""
    _need_zstd()
    if _ZSTD_STDLIB:
        d = _zstd.ZstdDecompressor()
        out = d.decompress(data, max_length=size + 1)
        # The end of the frame may still be pending once the output is full.
        while not d.eof and len(out) <= size:
            more = d.decompress(b"", max_length=size + 1 - len(out))
            if not more and not d.eof:
                raise ValueError("frame is cut short")
            out += more
        return out
    reader = _zstd.ZstdDecompressor(
        max_window_size=MAX_WINDOW).stream_reader(data)
    parts, left = [], size + 1
    while left:
        part = reader.read(left)
        if not part:
            break
        parts.append(part)
        left -= len(part)
    return b"".join(parts)


# ---------------------------------------------------------------------------
# Filters and bitmaps
# ---------------------------------------------------------------------------

_UNSIGNED = {1: "B", 2: "H", 4: "I", 8: "Q"}


def _shuffle(data, s):
    return b"".join(data[j::s] for j in range(s))


def _unshuffle(data, s):
    n = len(data) // s
    out = bytearray(len(data))
    for j in range(s):
        out[j::s] = data[j * n:(j + 1) * n]
    return bytes(out)


def _delta(data, s):
    fmt = "<%d%s" % (len(data) // s, _UNSIGNED[s])
    mask = (1 << (8 * s)) - 1
    v = struct.unpack(fmt, data)
    return struct.pack(fmt, *v[:1],
                       *((b - a) & mask for a, b in zip(v, v[1:])))


def _undelta(data, s):
    fmt = "<%d%s" % (len(data) // s, _UNSIGNED[s])
    mask = (1 << (8 * s)) - 1
    v = struct.unpack(fmt, data)
    return struct.pack(fmt, *accumulate(v, lambda a, b: (a + b) & mask))


_BYTE_BITS = [tuple(bool(b >> i & 1) for i in range(8)) for b in range(256)]


def _bits_from_bytes(raw, n, what):
    """Section F2: a list of n booleans. The caller has checked len(raw)."""
    out = []
    for b in raw:
        out.extend(_BYTE_BITS[b])
    _need(not any(out[n:]), "D2", "%s: unused bits of a bitmap are not zero",
          what)
    del out[n:]
    return out


def _bits_to_bytes(bits):
    out = bytearray((len(bits) + 7) // 8)
    for i, b in enumerate(bits):
        if b:
            out[i >> 3] |= 1 << (i & 7)
    return bytes(out)


def _text(raw, what):
    """Section D2: decode text and check it."""
    try:
        s = bytes(raw).decode("utf-8", "strict")
    except UnicodeDecodeError:
        raise MoxiError("D2", "%s is not valid UTF-8" % what) from None
    _need("\0" not in s, "D2", "%s contains a zero byte", what)
    return s


# ---------------------------------------------------------------------------
# Reader
# ---------------------------------------------------------------------------

class _Array:
    """A decoded ARRAY record. `data` holds None for missing elements; for a
    list array it holds the number of child elements of each element."""
    __slots__ = ("type", "logical", "ordered", "param", "length",
                 "null_count", "child", "data")


class _Reader:
    def __init__(self, buf, max_decoded_size, max_total_size, warnings):
        self.buf = buf
        self.view = memoryview(buf)
        self.limit = max_decoded_size
        self.total_limit = max_total_size
        if max_total_size is None:
            self.total_limit = max(self.limit, DEFAULT_RATIO * len(buf))
        self.warnings = warnings if warnings is not None else []

    def warn(self, section, message):
        self.warnings.append("section %s: %s" % (section, message))

    def text(self, raw, what):
        s = _text(raw, what)
        if not s.isascii() and not unicodedata.is_normalized("NFC", s):
            self.warn("U1", "%s is not in Normalization Form C" % what)
        return s

    # -- layer 1: header, trailer, blocks ------------------------------------

    def read_frame(self):
        buf, size = self.buf, len(self.buf)
        _need(buf[:9] == MAGIC, "D3", "bad magic: this is not a moxi file")
        _need(size >= HEADER_SIZE + TRAILER_SIZE, "D4",
              "the file is truncated (%d bytes)", size)
        major, minor = buf[9], buf[10]
        if (major, minor) != VERSION:
            raise MoxiUnsupported("format version %d.%d is not supported"
                                  % (major, minor))
        if any(buf[11:16]):
            self.warn("D3", "reserved header bytes are not zero")
        t = size - TRAILER_SIZE
        _need(buf[t + MAGIC_AT:t + MAGIC_AT + 8] == END_MAGIC, "D4", "bad end magic: the file is "
              "truncated or has trailing data")
        file_size, = struct.unpack_from("<Q", buf, t + 32)
        _need(file_size == size, "D4", "file_size is %d but the file has %d "
              "bytes", file_size, size)
        _need(size % 8 == 0, "D4", "the length of the file, %d, is not a "
              "multiple of 8", size)
        self.trailer = t
        self.sha256 = buf[size - HASH_SIZE:]
        self.dir_desc = S_BLOCK.unpack_from(buf, t)
        self.check_descriptor(self.dir_desc, "directory block")
        self.directory = self.decode_block(self.dir_desc, "directory block")

    def verify(self):
        """Section D4.1. This runs last, so that a damaged file is reported by
        the most telling rule that it breaks."""
        want = _compute_hash(self.buf)
        _need(self.sha256 == want, "D4.1", "sha256 is %s, but the bytes of the "
              "file give %s: the file was changed or damaged",
              self.sha256.hex(), want.hex())

    def check_descriptor(self, d, what):
        offset, stored, decoded, _, codec, filt, item, reserved = d
        _known(codec, {0: "none", 1: "zstd"}, what + ": codec", zero_ok=True)
        _known(filt, {0: "none", 1: "shuffle", 2: "delta"}, what + ": filter",
               zero_ok=True)
        _need(item in (1, 2, 4, 8), "D5.1", "%s: item_size %d is not 1, 2, 4 "
              "or 8", what, item)
        _need(offset % 8 == 0, "D5.1", "%s: offset %d is not a multiple of 8",
              what, offset)
        _need(offset >= HEADER_SIZE and offset + stored <= self.trailer,
              "D5.1", "%s does not lie between the header and the trailer", what)
        if decoded == 0:
            _need(stored == 0 and codec == 0 and filt == 0, "D5.1",
                  "%s: an empty block needs stored_size, codec and filter 0",
                  what)
            _need(d[3] == 0, "D5.1", "%s: an empty block needs crc32 0", what)
        if filt == 0:
            _need(item == 1, "D5.1", "%s: item_size is %d without a filter",
                  what, item)
        else:
            _need(decoded % item == 0, "D5.1", "%s: decoded_size %d is not a "
                  "multiple of item_size %d", what, decoded, item)
        if codec == 0:
            _need(stored == decoded, "D5.2", "%s: stored_size differs from "
                  "decoded_size without a codec", what)
        if reserved:
            self.warn("D5.1", "%s: reserved byte is not zero" % what)

    def decode_block(self, d, what):
        offset, stored, decoded, crc, codec, filt, item, _ = d
        raw = self.view[offset:offset + stored]
        _need(zlib.crc32(raw) == crc, "D5.1", "%s: CRC mismatch", what)
        if decoded > self.limit:
            raise MoxiLimit("%s: decoded_size %d exceeds the limit of %d"
                            % (what, decoded, self.limit))
        if codec == 1:
            try:
                end, window, dict_id, content = _zstd_frame(raw)
            except ValueError as e:
                raise MoxiError("D5.2", "%s: %s" % (what, e)) from None
            _need(end == stored, "D5.2", "%s: bytes follow the Zstandard frame",
                  what)
            _need(dict_id == 0, "D5.2", "%s: the frame uses a dictionary", what)
            _need(window <= MAX_WINDOW, "D5.2", "%s: the frame needs a window "
                  "of %d bytes", what, window)
            _need(content is None or content == decoded, "D5.2", "%s: the "
                  "frame's content size differs from decoded_size", what)
            if content is None:
                self.warn("D16.5", "%s: the frame has no content size" % what)
            try:
                out = _zstd_decompress(bytes(raw), decoded)
            except RuntimeError:
                raise
            except Exception as e:
                raise MoxiError("D5.2", "%s: zstd: %s" % (what, e)) from None
            _need(len(out) == decoded, "D5.2", "%s: the frame does not decode "
                  "to decoded_size bytes", what)
        else:
            out = bytes(raw)
        if filt:
            out = _unshuffle(out, item)
            if filt == 2:
                out = _undelta(out, item)
        return out

    def check_block_layout(self):
        """Section D5.1: no overlaps, and gaps are short and zero."""
        spans = []
        for i, d in enumerate(self.tables[T_BLOCK]):
            if d[2]:
                spans.append((d[0], d[1], 0, "block %d" % i))
            else:
                # An empty block has no bytes, so it overlaps nothing.
                _need(d[0] <= self.dir_desc[0], "D5.1", "empty block %d lies "
                      "after the start of the directory", i)
        spans.append((self.dir_desc[0], self.dir_desc[1], 1, "directory"))
        spans.sort()
        _need(spans[-1][2] == 1, "D6", "%s lies after the directory",
              spans[-1][3])
        end, before = HEADER_SIZE, "the header"
        for offset, stored, _, name in spans:
            _need(offset >= end, "D5.1", "%s overlaps %s", name, before)
            _need(offset - end < 8, "D5.1", "the gap between %s and %s is %d "
                  "bytes", before, name, offset - end)
            _need(not any(self.buf[end:offset]), "D5.1", "the gap between %s "
                  "and %s is not zero", before, name)
            end, before = offset + stored, name
        _need(self.trailer - end < 8, "D4", "there are %d bytes between the "
              "directory and the trailer", self.trailer - end)
        _need(not any(self.buf[end:self.trailer]), "D4", "the padding before "
              "the trailer is not zero")

    # -- layer 2: directory --------------------------------------------------

    def read_directory(self):
        d = self.directory
        _need(len(d) >= 8, "D6.1", "the directory is shorter than its header")
        n, reserved = struct.unpack_from("<II", d, 0)
        head = 8 + 24 * n
        _need(head <= len(d), "D6.1", "the table entries do not fit in the "
              "directory")
        if reserved:
            self.warn("D6.1", "reserved directory header bytes are not zero")
        self.tables, spans, last = {}, [], -1
        for i in range(n):
            tid, flags, rsize, count, offset = S_TABLE.unpack_from(d, 8 + 24 * i)
            name = "table %s" % TABLE_NAMES.get(tid, tid)
            _need(tid > last, "D6.1", "table entries are not sorted by id, or "
                  "an id is repeated")
            last = tid
            _flags(flags, 1, name)
            _need(offset % 8 == 0, "D6.1", "%s does not start at a multiple "
                  "of 8", name)
            _need(offset + rsize * count <= len(d), "D6.1", "%s does not lie "
                  "inside the directory", name)
            if rsize * count:
                _need(offset >= head, "D6.1", "%s overlaps the table entries",
                      name)
                spans.append((offset, offset + rsize * count, name))
            _need(rsize % 8 == 0 or tid == T_NAMES, "D6.1", "%s: record_size "
                  "%d is not a multiple of 8", name, rsize)
            _need(count < NONE or tid == T_NAMES, "D6.1", "%s has too many "
                  "records", name)
            if tid not in TABLE_NAMES:
                if flags & 1:
                    raise MoxiUnsupported("unknown critical %s" % name)
                continue
            _need(flags & 1, "D6.2", "%s is not marked critical", name)
            if tid == T_NAMES:
                _need(rsize == 1, "D6.1", "NAMES has record_size %d", rsize)
                _need(count < 1 << 32, "D6.1", "NAMES is too long")
                self.tables[tid] = d[offset:offset + count]
                continue
            rec = S_RECORD[tid]
            _need(rsize >= rec.size, "D6.1", "%s: record_size %d is smaller "
                  "than %d", name, rsize, rec.size)
            self.tables[tid] = [rec.unpack_from(d, offset + k * rsize)
                                for k in range(count)]
        spans.sort()
        for a, b in zip(spans, spans[1:]):
            _need(b[0] >= a[1], "D6.1", "%s overlaps %s", b[2], a[2])
        for tid, name in TABLE_NAMES.items():
            _need(tid in self.tables, "D6.2", "table %s is absent", name)
        self.read_names()
        self.check_lengths()

    def read_names(self):
        """Section F6.3: one name for each record of six tables, in order, and
        a zero byte after each."""
        raw = self.tables[T_NAMES]
        want = sum(len(self.tables[t]) for t in NAMED)
        _need(not raw or raw[-1] == 0, "D6.3", "the last name in NAMES has no "
              "zero byte after it")
        names = raw.split(b"\0")[:-1]
        _need(len(names) == want, "D6.3", "NAMES has %d names for %d records",
              len(names), want)
        self.names = {}
        for t in NAMED:
            n = len(self.tables[t])
            self.names[t], names = names[:n], names[n:]

    def check_lengths(self):
        """Entries and nodes have numbers below NONE. This is known before any
        array is decoded."""
        for i, r in enumerate(self.tables[T_AXIS]):
            _need(r[3] <= MAX_ENTRIES, "D8.1", "axis %d has %d entries, which "
                  "is more than a file can number", i, r[3])
        for i, r in enumerate(self.tables[T_TREE]):
            _need(r[2] <= MAX_ENTRIES, "D11.2", "tree %d has %d nodes, which "
                  "is more than a file can number", i, r[2])

    def name(self, tid, number, what):
        return self.text(self.names[tid][number], what)

    def record(self, tid, number, section, what, optional=False):
        """Check a record number. Returns None for an allowed NONE."""
        if number == NONE:
            _need(optional, section, "%s is NONE", what)
            return None
        _need(number < len(self.tables[tid]), section, "%s: there is no %s "
              "record %d", what, TABLE_NAMES[tid], number)
        return number

    # -- layer 3: arrays -----------------------------------------------------

    def read_arrays(self):
        self.blocks = []
        for i, d in enumerate(self.tables[T_BLOCK]):
            self.check_descriptor(d, "block %d" % i)
        self.check_block_layout()
        self.check_used_once()
        total = self.dir_desc[2] + sum(d[2] for d in self.tables[T_BLOCK])
        if total > self.total_limit:
            raise MoxiLimit("the file decodes to %d bytes, which exceeds the "
                            "limit of %d" % (total, self.total_limit))
        for i, d in enumerate(self.tables[T_BLOCK]):
            self.blocks.append(self.decode_block(d, "block %d" % i))
        self.arrays = [self.decode_array(i, r)
                       for i, r in enumerate(self.tables[T_ARRAY])]
        self.check_children()

    def check_used_once(self):
        """Section D7.1: a block has one place in one array, and an array one
        place in the file, but for the two maps of a symmetric matrix."""
        blocks = [b for r in self.tables[T_ARRAY] for b in r[3:6]]
        arrays = [r[6] for r in self.tables[T_ARRAY]]
        for tid, columns in ((T_AXIS, (2,)), (T_FIELD, (3, 4)),
                             (T_CHUNK, (2, 3, 4)), (T_TREE, (3, 4, 5, 6)),
                             (T_ATTR, (4,))):
            arrays += [r[c] for r in self.tables[tid] for c in columns]
        for r in self.tables[T_MATRIX]:
            shared = r[10] & SYMMETRIC and r[2] == r[3]
            arrays += r[2:3] if shared else r[2:4]
        for name, used in (("block", blocks), ("array", arrays)):
            seen = set()
            for k in used:
                _need(k == NONE or k not in seen, "D7.1", "%s %d is used "
                      "twice", name, k)
                seen.add(k)

    def block(self, number, what):
        self.record(T_BLOCK, number, "D7.1", what)
        return self.blocks[number]

    def decode_array(self, i, r):
        tcode, lcode, flags, validity, data, extra, child, param, length, \
            null_count = r
        what = "array %d" % i
        _known(tcode, TYPE_NAMES, what + ": type")
        _flags(flags, 1, what)
        _known(lcode, LOGICAL_NAMES, what + ": logical type", zero_ok=True)
        a = _Array()
        a.type, a.logical = TYPE_NAMES[tcode], LOGICAL_NAMES[lcode]
        a.length, a.null_count, a.param = length, null_count, param
        a.ordered = bool(flags & 1)
        _need(a.type in LOGICAL_PHYSICAL[a.logical], "D7.4", "%s: logical type "
              "%s on physical type %s", what, a.logical, a.type)
        _need(a.logical == "enum" or not a.ordered, "D7.1", "%s: ordered flag "
              "on an array that is not an enum", what)
        if a.logical == "ref":
            self.record(T_AXIS, param, "D7.4", "%s: logical_param" % what)
        else:
            _need(param == 0, "D7.1", "%s: logical_param is not zero", what)

        if a.type != "string":
            _need(extra == NONE, "D7.2", "%s: extra_block on type %s", what,
                  a.type)
        else:
            _need(extra != NONE, "D7.2", "%s: a string array without an "
                  "extra_block", what)
        a.child = None
        if a.type == "list" or a.logical == "enum":
            a.child = self.record(T_ARRAY, child, "D7.2",
                                  "%s: child_array" % what)
        else:
            _need(child == NONE, "D7.2", "%s: child_array on type %s, logical "
                  "type %s", what, a.type, a.logical)

        # Missing elements
        present = None
        if validity == NONE:
            _need(null_count == 0, "D7.3", "%s: null_count is %d but there is "
                  "no validity block", what, null_count)
        else:
            raw = self.block(validity, "%s: validity_block" % what)
            _need(len(raw) == (length + 7) // 8, "D7.3", "%s: the validity "
                  "block has %d bytes for %d elements", what, len(raw), length)
            present = _bits_from_bytes(raw, length, what)
            clear = present.count(False)
            _need(clear == null_count, "D7.3", "%s: null_count is %d but %d "
                  "bits are clear", what, null_count, clear)
            if not clear:
                present = None
                self.warn("D16.3", "%s has a validity block but no missing "
                          "elements" % what)

        # Values
        raw = self.block(data, "%s: data_block" % what)
        if a.type == "bool":
            want = (length + 7) // 8
        elif a.type in ("string", "list"):
            want = 8 * (length + 1)
        else:
            want = length * _NUMERIC[a.type][2]
        _need(len(raw) == want, "D7.2", "%s: the data block has %d bytes, but "
              "%d %s elements need %d", what, len(raw), length, a.type, want)
        if a.type == "bool":
            a.data = _bits_from_bytes(raw, length, what)
            zero = not any(v and not p for v, p in zip(a.data, present)) \
                if present else True
        elif a.type in ("string", "list"):
            offsets = struct.unpack("<%dQ" % (length + 1), raw)
            _need(offsets[0] == 0, "D7.2", "%s: offsets[0] is not 0", what)
            sizes = [b - c for b, c in zip(offsets[1:], offsets)]
            _need(not sizes or min(sizes) >= 0, "D7.2", "%s: offsets decrease",
                  what)
            if a.type == "string":
                text = self.block(extra, "%s: extra_block" % what)
                _need(offsets[-1] == len(text), "D7.2", "%s: the last offset is "
                      "%d but extra_block has %d bytes", what, offsets[-1],
                      len(text))
                a.data = [self.text(text[offsets[k]:offsets[k + 1]],
                                    "%s, element %d" % (what, k))
                          for k in range(length)]
            else:
                total = self.tables[T_ARRAY][child][8]
                _need(offsets[-1] == total, "D7.2", "%s: the last offset is %d "
                      "but the child has %d elements", what, offsets[-1], total)
                a.data = sizes
            zero = present is None or not any(
                s and not p for s, p in zip(sizes, present))
        else:
            _, letter, width = _NUMERIC[a.type]
            a.data = list(struct.unpack("<%d%s" % (length, letter), raw))
            if a.type in FLOATS:
                # One shared NaN object: list comparison then treats NaNs as
                # equal, and payloads are not part of the model.
                a.data = [math.nan if v != v else v for v in a.data]
            zero = True
            if present:
                empty = bytes(width)
                zero = all(p or raw[k * width:(k + 1) * width] == empty
                           for k, p in enumerate(present))
        _need(zero, "D7.3", "%s: the data under a missing element is not zero",
              what)
        if present:
            a.data = [v if p else None for v, p in zip(a.data, present)]
        return a

    def check_children(self):
        for i, a in enumerate(self.arrays):
            what = "array %d" % i
            _need(a.type != "list" or self.arrays[a.child].type != "list",
                  "D7.2", "%s: a list of lists", what)
            if a.logical == "enum":
                lv = self.arrays[a.child]
                _need(lv.type == "string" and lv.logical == "none", "D7.4",
                      "%s: the enum levels are not a string array", what)
                _need(lv.null_count == 0, "D7.4", "%s: an enum level is missing",
                      what)
                _need(len(set(lv.data)) == lv.length, "D7.4", "%s: enum levels "
                      "are repeated", what)
                _need(all(v is None or v < lv.length for v in a.data), "D7.4",
                      "%s: enum code out of range", what)
            elif a.logical == "ref":
                n = self.tables[T_AXIS][a.param][3]
                _need(all(v is None or v < n for v in a.data), "D7.4",
                      "%s: ref value out of range", what)

    def array(self, number, section, what, optional=False, types=None,
              logical=("none",), length=None, no_missing=False):
        if self.record(T_ARRAY, number, section, what, optional) is None:
            return None
        a = self.arrays[number]
        _need(types is None or a.type in types, section,
              "%s has type %s", what, a.type)
        _need(logical is None or a.logical in logical, section,
              "%s has logical type %s", what, a.logical)
        _need(length is None or a.length == length, section,
              "%s has %d elements, not %s", what, a.length, length)
        _need(not no_missing or a.null_count == 0, section,
              "%s has missing elements", what)
        return a

    def model_array(self, a):
        """The model image of a decoded array (see README.md)."""
        if a is None:
            return None
        m = {"type": a.type, "logical": a.logical}
        if a.logical == "enum":
            m["ordered"] = a.ordered
            m["levels"] = list(self.arrays[a.child].data)
        elif a.logical == "ref":
            m["axis"] = a.param
        m["data"] = list(a.data)
        if a.type == "list":
            m["child"] = self.model_array(self.arrays[a.child])
        return m

    # -- layer 4: objects ----------------------------------------------------

    def reserved(self, section, what, value):
        if any(value) if isinstance(value, bytes) else value:
            self.warn(section, "%s: reserved bytes are not zero" % what)

    def unique(self, seen, value, section, what):
        _need(value not in seen, section, "%s is repeated", what)
        seen.add(value)

    def read_axes(self):
        out, names = [], set()
        _need(self.tables[T_AXIS], "D8.1", "there is no sample axis")
        for i, r in enumerate(self.tables[T_AXIS]):
            flags, reserved, ids, length = r
            what = "axis %d" % i
            name = self.name(T_AXIS, i, what + ": name")
            _need(name, "D8.1", "%s: the name is empty", what)
            self.unique(names, name, "D8.1", what + ": name %r" % name)
            _need(flags <= 1, "D8.1", "%s: bits 1 to 7 of the flags must be "
                  "zero, and the flags are 0x%02x", what, flags)
            _need(i > 0 or not flags, "D8.1", "axis 0 is the sample axis, and "
                  "its feature flag is set")
            self.reserved("D8.1", what, reserved)
            a = self.array(ids, "D8.1", what + ": ids_array", types=("string",),
                           length=length, no_missing=True)
            _need("" not in a.data, "D8.1", "%s: an identifier is empty", what)
            _need(len(set(a.data)) == length, "D8.1", "%s: identifiers are "
                  "repeated", what)
            out.append({"name": name, "feature": flags == 1,
                        "ids": list(a.data)})
        return out

    def read_fields(self):
        out, names, last, history = [], set(), (-1, -1), None
        for i, r in enumerate(self.tables[T_FIELD]):
            otype, reserved, owner, values, reason = r
            what = "field %d" % i
            name = self.name(T_FIELD, i, what + ": name")
            _need(name, "D9.3", "%s: the name is empty", what)
            kind = _known(otype, OWNER_NAMES, what + ": owner_type",
                          zero_ok=True)
            _need(kind in FIELD_OWNERS, "D9.2", "%s: a field cannot be owned by "
                  "a %s", what, kind)
            _need((otype, owner) >= last, "D9.3", "the FIELD table is not "
                  "sorted by owner")
            last = (otype, owner)
            self.reserved("D9.1", what, reserved)
            self.unique(names, (otype, owner, name), "D9.3",
                        "%s: name %r" % (what, name))
            if kind == "axis":
                self.record(T_AXIS, owner, "D9.2", what + ": owner")
                length = self.tables[T_AXIS][owner][3]
            elif kind == "history":
                _need(owner == 0, "D9.2", "%s: owner is not 0", what)
                length = history
            else:
                self.record(T_MATRIX, owner, "D9.2", what + ": owner")
                length = self.tables[T_MATRIX][owner][
                    4 if kind == "matrix_rows" else 5]
            self.record(T_ARRAY, values, "D9.1", what + ": array")
            a = self.array(values, "D9.3", what + ": array", logical=None,
                           length=length)
            if kind == "history":
                history = a.length
                want = HISTORY_TYPES.get(name)
                values = self.model_array(a)
                _need(not want or not _wrong_column(want, values), "D14",
                      "the column %r of the history must have the type %s, "
                      "and has the type %s", name,
                      want and want.replace("string*", "list of string"),
                      _type_in_words(values))
                if name == "inputs" and not _all_inputs(values):
                    self.warn("D16.6", "the column 'inputs' of the history "
                              "holds something other than hashes in text form")
            b = self.array(reason, "D9.4", what + ": reason_array",
                           optional=True, logical=("enum",), length=a.length)
            if b:
                _need(all(v is None or w is None
                          for v, w in zip(a.data, b.data)), "D9.4",
                      "%s: a reason is given for a value that is present", what)
            out.append({"name": name, "owner_type": kind, "owner": owner,
                        "values": self.model_array(a),
                        "reason": self.model_array(b)})
        return out

    def read_map(self, number, axis, n, what):
        a = self.array(number, "D10.1", what, optional=True,
                       types=("uint32",), length=n, no_missing=True)
        size = self.tables[T_AXIS][axis][3]
        if a is None:
            _need(n == size, "D10.1", "%s is NONE, but the matrix has %d "
                  "entries and the axis %d", what, n, size)
        else:
            _need(all(v < size for v in a.data), "D10.1", "%s: value out of "
                  "range", what)
            _need(len(set(a.data)) == n, "D10.1", "%s: values are repeated",
                  what)
        return a

    def read_matrices(self):
        out, names, next_chunk = [], set(), 0
        for i, r in enumerate(self.tables[T_MATRIX]):
            row_axis, col_axis, row_map, col_map, n_rows, n_cols, \
                n_stored, first, n_chunks, elem, flags, reserved = r
            what = "matrix %d" % i
            name = self.name(T_MATRIX, i, what + ": name")
            _need(name, "D10.1", "%s: the name is empty", what)
            self.unique(names, name, "D10.1", what + ": name %r" % name)
            self.record(T_AXIS, row_axis, "D10.1", what + ": row_axis")
            self.record(T_AXIS, col_axis, "D10.1", what + ": col_axis")
            _known(elem, TYPE_NAMES, what + ": elem_type")
            _need(elem <= 11, "D10.1", "%s: elem_type %d", what, elem)
            _need(not flags & ~(SPARSE | IMPLICIT_MISSING | SYMMETRIC), "D10.1",
                  "%s: a flag bit is set that must be zero", what)
            self.reserved("D10.1", what, reserved)
            sym, layout = bool(flags & SYMMETRIC), LAYOUTS[flags & SPARSE]
            implicit = bool(flags & IMPLICIT_MISSING)
            _need(layout == "sparse" or not implicit, "D10.1", "%s: dense, but "
                  "with implicit missing", what)
            rm = self.read_map(row_map, row_axis, n_rows, what + ": row_map")
            cm = self.read_map(col_map, col_axis, n_cols, what + ": col_map")
            if sym:
                _need(row_axis == col_axis, "D10.1", "%s: symmetric over two "
                      "different axes", what)
                _need(row_map == col_map, "D10.1", "%s: symmetric with "
                      "different maps", what)
                _need(n_rows == n_cols, "D10.1", "%s: symmetric but not square",
                      what)
            m = {"name": name, "row_axis": row_axis, "col_axis": col_axis,
                 "row_map": self.model_array(rm),
                 "col_map": self.model_array(cm),
                 "n_rows": n_rows, "n_cols": n_cols,
                 "elem_type": TYPE_NAMES[elem], "layout": layout,
                 "implicit_missing": implicit, "symmetric": sym, "chunks": []}
            _need(first == next_chunk, "D10.1", "%s: first_chunk is %d, not %d",
                  what, first, next_chunk)
            next_chunk += n_chunks
            _need(next_chunk <= len(self.tables[T_CHUNK]), "D10.3", "%s: chunks "
                  "lie outside the CHUNK table", what)
            row = total = 0
            for c in range(n_chunks):
                chunk, stored = self.read_chunk(m, first + c, row)
                m["chunks"].append(chunk)
                row += chunk["row_count"]
                total += stored
            _need(row == n_rows, "D10.3", "%s: the chunks cover %d of %d rows",
                  what, row, n_rows)
            if layout == "dense":
                want = n_rows * (n_rows + 1) // 2 if sym else n_rows * n_cols
                _need(n_stored == want, "D10.1", "%s: n_stored is %d, not %d",
                      what, n_stored, want)
            _need(n_stored == total, "D10.1", "%s: n_stored is %d but the "
                  "chunks hold %d entries", what, n_stored, total)
            out.append(m)
        _need(next_chunk == len(self.tables[T_CHUNK]), "D10.1", "the CHUNK "
              "table has %d records, but the matrices have %d chunks",
              len(self.tables[T_CHUNK]), next_chunk)
        return out

    def read_chunk(self, m, number, row):
        start, count, values, indices, offsets, reserved = \
            self.tables[T_CHUNK][number]
        what = "chunk %d (matrix %r)" % (number, m["name"])
        self.reserved("D10.3", what, reserved)
        _need(start == row, "D10.3", "%s: row_start is %d, not %d", what, start,
              row)
        _need(count >= 1, "D10.3", "%s has no rows", what)
        _need(start + count <= m["n_rows"], "D10.3", "%s runs past the last "
              "row", what)
        sym, types = m["symmetric"], (m["elem_type"],)
        if m["layout"] == "dense":
            _need(indices == NONE and offsets == NONE, "D10.3", "%s: a dense "
                  "chunk has indices or offsets", what)
            if sym:
                stored = count * start + count * (count + 1) // 2
            else:
                stored = count * m["n_cols"]
            v = self.array(values, "D10.3", what + ": values_array",
                           types=types, length=stored)
            return {"row_count": count, "offsets": None, "indices": None,
                    "values": list(v.data)}, stored
        o = self.array(offsets, "D10.3", what + ": offsets_array",
                       types=("uint64",), length=count + 1, no_missing=True)
        off = o.data
        _need(off[0] == 0, "D10.3", "%s: offsets[0] is not 0", what)
        _need(all(a <= b for a, b in zip(off, off[1:])), "D10.3",
              "%s: offsets decrease", what)
        stored = off[-1]
        x = self.array(indices, "D10.3", what + ": indices_array",
                       types=("uint32",), length=stored, no_missing=True)
        v = self.array(values, "D10.3", what + ": values_array",
                       optional=m["elem_type"] == "bool", types=types,
                       length=stored)
        for k in range(count):
            cols = x.data[off[k]:off[k + 1]]
            if not cols:
                continue
            _need(all(a < b for a, b in zip(cols, cols[1:])), "D10.3",
                  "%s: column numbers of row %d do not increase", what,
                  start + k)
            _need(cols[-1] < m["n_cols"], "D10.3", "%s: column number out of "
                  "range in row %d", what, start + k)
            _need(not sym or cols[-1] <= start + k, "D10.2", "%s: row %d stores "
                  "a cell above the diagonal of a symmetric matrix", what,
                  start + k)
        _need(v is None or self.tables[T_ARRAY][values][3] == NONE, "D10.2",
              "%s: the values_array of a sparse matrix has a validity bitmap",
              what)
        cells = None if v is None else list(v.data)
        if cells is not None and not m["implicit_missing"]:
            cells = [None if is_zero(z) else z for z in cells]
        return {"row_count": count, "offsets": list(off),
                "indices": list(x.data),
                "values": cells}, stored

    def read_trees(self):
        out, names = [], set()
        for i, r in enumerate(self.tables[T_TREE]):
            axis, flags, n_nodes, parent, length, label, support = r
            what = "tree %d" % i
            name = self.name(T_TREE, i, what + ": name")
            _need(name, "D11.1", "%s: the name is empty", what)
            self.record(T_AXIS, axis, "D11.1", what + ": axis")
            _flags(flags, 1, what)
            self.unique(names, (axis, name), "D11.1", what + ": name %r" % name)
            n = self.tables[T_AXIS][axis][3]
            _need(n_nodes >= n, "D11.2", "%s: n_nodes is less than the axis "
                  "length", what)
            p = self.array(parent, "D11.2", what + ": parent_array",
                           types=("uint32",), length=n_nodes, no_missing=True)
            has_child = set()
            for k, q in enumerate(p.data):
                if q == NONE:
                    _need(k < n or k == n_nodes - 1, "D11.2", "%s: internal "
                          "node %d is not the last node but has no parent",
                          what, k)
                else:
                    _need(n <= q < n_nodes and k < q, "D11.2", "%s: node %d has "
                          "parent %d", what, k, q)
                    has_child.add(q)
            _need(len(has_child) == n_nodes - n, "D11.2", "%s: an internal node "
                  "has no children", what)
            ln = self.array(length, "D11.3", what + ": length_array",
                            optional=True, types=("float64",),
                            length=n_nodes)
            if ln:
                _need(all(v is None or v == 0 or p.data[k] != NONE
                          for k, v in enumerate(ln.data[:n])), "D11.3",
                      "%s: a tip with no parent has a branch length", what)
            lb = self.array(label, "D11.3", what + ": label_array",
                            optional=True, types=("string",),
                            length=n_nodes - n)
            sp = self.array(support, "D11.3", what + ": support_array",
                            optional=True, types=("float64",),
                            length=n_nodes - n)
            out.append({"name": name, "axis": axis, "rooted": bool(flags & 1),
                        "parent": self.model_array(p),
                        "length": self.model_array(ln),
                        "label": self.model_array(lb),
                        "support": self.model_array(sp)})
        return out

    def level_field(self, number, axis, what, optional=False):
        if self.record(T_FIELD, number, "D12", what, optional) is None:
            return None
        r = self.tables[T_FIELD][number]
        _need(r[0] == 1 and r[2] == axis, "D12", "%s: field %d does not belong "
              "to the hierarchy's axis", what, number)
        return self.arrays[r[3]]

    def read_hierarchies(self):
        out, names, next_level = [], set(), 0
        for i, r in enumerate(self.tables[T_HIERARCHY]):
            axis, first, n_levels, reserved = r
            what = "hierarchy %d" % i
            name = self.name(T_HIERARCHY, i, what + ": name")
            _need(name, "D12", "%s: the name is empty", what)
            self.record(T_AXIS, axis, "D12", what + ": axis")
            self.unique(names, (axis, name), "D12", what + ": name %r" % name)
            self.reserved("D12", what, reserved)
            _need(n_levels >= 1, "D12", "%s has no levels", what)
            _need(first == next_level, "D12", "%s: first_level is %d, not %d",
                  what, first, next_level)
            next_level += n_levels
            _need(next_level <= len(self.tables[T_LEVEL]), "D12",
                  "%s: levels lie outside the LEVEL table", what)
            levels, seen = [], set()
            for k in range(n_levels):
                field, conf = self.tables[T_LEVEL][first + k]
                w = "%s, level %d" % (what, k)
                a = self.level_field(field, axis, w)
                self.unique(seen, field, "D12", "%s: field %d" % (w, field))
                _need(a.type == "string" or a.logical == "enum", "D12",
                      "%s: the field is neither a string nor an enum", w)
                values = a.data
                if a.logical == "enum":
                    lv = self.arrays[a.child].data
                    values = [None if v is None else lv[v] for v in values]
                _need("" not in values, "D12", "%s: an empty string stands for "
                      "an unassigned level", w)
                b = self.level_field(conf, axis, w + ": confidence_field",
                                     optional=True)
                _need(b is None or (b.type in _NUMERIC and
                                    b.logical == "none"), "D12",
                      "%s: the confidence field is not numeric", w)
                levels.append({"field": field,
                               "confidence": None if b is None else conf})
            out.append({"name": name, "axis": axis, "levels": levels})
        _need(next_level == len(self.tables[T_LEVEL]), "D12", "the LEVEL table "
              "has %d records, but the hierarchies have %d levels",
              len(self.tables[T_LEVEL]), next_level)
        return out

    def read_attributes(self, matrices):
        out, last, required = [], None, set()
        table = {"axis": T_AXIS, "field": T_FIELD, "matrix": T_MATRIX,
                 "tree": T_TREE, "hierarchy": T_HIERARCHY}
        for i, r in enumerate(self.tables[T_ATTR]):
            otype, flags, res1, owner, number, res2 = r
            what = "attribute %d" % i
            key = self.name(T_ATTR, i, what + ": key")
            kind = _known(otype, OWNER_NAMES, what + ": owner_type",
                          zero_ok=True)
            _need(kind in ATTR_OWNERS, "D9.2", "%s: an attribute cannot be "
                  "owned by %s", what, kind)
            if kind == "file":
                _need(owner == 0, "D13", "%s: owner is not 0", what)
            else:
                self.record(table[kind], owner, "D13", what + ": owner")
            _flags(flags, 1, what)
            self.reserved("D13", what, res1)
            self.reserved("D13", what, res2)
            this = (otype, owner, key.encode("utf-8"))
            _need(this != last, "D13", "%s: key %r is repeated", what, key)
            _need(last is None or this > last, "D13", "the ATTR table is not "
                  "sorted by owner and key")
            last = this
            _need(key != "", "D13", "%s: the key is empty", what)
            _need(not _CONTROL.search(key), "D13", "%s: the key %r has a "
                  "control character", what, key)
            want = REGISTERED[kind].get(key)
            if want is None and key.lower() in REGISTERED[kind]:
                self.warn("U2.1", "%s: %r differs from a registered key of a %s "
                          "only by case" % (what, key, kind))
            a = self.array(number, "D13", what + ": array", logical=None)
            scalar = bool(flags & 1)
            _need(not scalar or a.length == 1, "D13", "%s: a scalar has %d "
                  "elements", what, a.length)
            value = self.model_array(a)
            _need(not want or not _wrong_type(want, value, scalar), "D13.1",
                  "%r of %s must be %s, and is %s of type %s", key,
                  "the file" if kind == "file" else "%s %d" % (kind, owner),
                  "a sequence of strings" if want == "string*"
                  else "one %s" % want, "one value" if scalar
                  else "a sequence",
                  a.type if a.logical == "none" else a.logical)
            if kind == "file" and key == "default":
                _need(any(m["name"] == a.data[0] for m in matrices), "D15.2",
                      "the attribute 'default' names no matrix of the file")
            elif kind == "file" and key in REQUIRED:
                required.add(key)
                _need(a.data[0] is not None, "D15.1", "the attribute %r is "
                      "missing its value", key)
                _need(a.data[0] != "", "D15.1", "the attribute %r is empty",
                      key)
            elif want and key == "derived_from" and \
                    not _all_hashes(a.data):
                self.warn("D16.6", "'derived_from' holds something other than "
                          "hashes in text form")
            elif want and key == "identifier":
                _need(a.data[0] != "", "D15.5", "the attribute 'identifier' is "
                      "empty")
            out.append({"key": key, "owner_type": kind, "owner": owner,
                        "scalar": scalar, "value": value})
        for key in REQUIRED:
            _need(key in required, "D15.1", "the file has no attribute %r", key)
        return out

    def check_run_dates(self, fields, attributes):
        """Section D15.4: `run_date` is a field or an attribute, not both."""
        found = set()
        for i, f in enumerate(fields):
            if f["name"] == "run_date" and f["owner_type"] != "axis" and \
                    f["owner_type"] != "history":
                _need(f["values"]["logical"] in ("date", "datetime"), "D15.4",
                      "field %d: 'run_date' is not a date or datetime", i)
                found.add(f["owner"])
        for t in attributes:
            if t["owner_type"] == "matrix" and t["key"] == "run_date":
                _need(t["owner"] not in found, "D15.4", "matrix %d has "
                      "'run_date' both as an attribute and as a field",
                      t["owner"])

    def check_keys(self, axes, fields, attributes):
        """Section D15.3: what the structural keys name."""
        columns = [{} for _ in axes]        # of each axis, by name
        for f in fields:
            if f["owner_type"] == "axis":
                columns[f["owner"]][f["name"]] = f["values"]
        of_file, of_axis = structural_keys(attributes, len(axes))
        for key, name in of_file.items():
            _need(any(name in c for c in columns), "D15.3", "%r of the file "
                  "names the field %r, which no axis has", key, name)
        for i, (own, has) in enumerate(zip(of_axis, columns)):
            for key, name in own.items():
                _need(name is None or name in has, "D15.3", "axis %d: %r names the field %r, "
                      "which the axis does not have", i, key, name)
            at = {k: has[n] for k, n in {**of_file, **own}.items()
                  if n in has}
            a = at.get("subject_key")
            _need(a is None or a["logical"] in ("ref", "enum") or
                  a["logical"] == "none" and a["type"] == "string", "D15.3",
                  "axis %d: the field of 'subject_key' is not an enum, a "
                  "string or a ref", i)
            a = at.get("time_key")
            _need(a is None or a["logical"] in ("date", "datetime", "enum") or
                  a["logical"] == "none" and a["type"] in _NUMERIC, "D15.3",
                  "axis %d: the field of 'time_key' is no time", i)
            a = at.get("batch_key")
            _need(a is None or a["logical"] in ("enum", "ref") or
                  a["logical"] == "none" and a["type"] == "string", "D15.3",
                  "axis %d: the field of 'batch_key' names no batch", i)

    def read_model(self):
        self.read_frame()
        self.read_directory()
        self.read_arrays()
        # MATRIX and AXIS records are used by read_fields before they are
        # checked themselves, but only for lengths that are checked later.
        axes, fields = self.read_axes(), self.read_fields()
        matrices = self.read_matrices()
        trees, hierarchies = self.read_trees(), self.read_hierarchies()
        attributes = self.read_attributes(matrices)
        self.check_run_dates(fields, attributes)
        self.check_keys(axes, fields, attributes)
        return {"version": list(VERSION), "sha256": self.sha256.hex(),
                "axes": axes, "fields": fields, "matrices": matrices,
                "trees": trees, "hierarchies": hierarchies,
                "attributes": attributes}

    def check_canonical(self):
        """The parts of section D16 that show in the file. Not following them
        does not make a file invalid."""
        end = HEADER_SIZE
        blocks = [("block %d" % i, d)
                  for i, d in enumerate(self.tables[T_BLOCK])]
        for name, d in blocks + [("the directory", self.dir_desc)]:
            _need(d[0] == _align8(end), "D16.1", "%s is at offset %d, not %d",
                  name, d[0], _align8(end))
            end = d[0] + d[1]
        t = self.tables
        used = {a.child for a in self.arrays}
        for tid, columns in ((T_AXIS, (2,)), (T_FIELD, (3, 4)),
                             (T_MATRIX, (2, 3)), (T_CHUNK, (2, 3, 4)),
                             (T_TREE, (3, 4, 5, 6)), (T_ATTR, (4,))):
            used.update(r[c] for r in t[tid] for c in columns)
        for i in range(len(t[T_ARRAY])):
            _need(i in used, "D16.2", "nothing refers to array %d", i)
        used = {b for r in t[T_ARRAY] for b in r[3:6]}
        for i in range(len(t[T_BLOCK])):
            _need(i in used, "D16.2", "nothing refers to block %d", i)


def structural_keys(attributes, n_axes):
    """The names of fields that the structural keys of the file give, and
    those of each axis. A key of the file whose value is missing is left out;
    that of an axis is None, which says that the axis has no such key."""
    of_file, of_axis = {}, [{} for _ in range(n_axes)]
    for t in attributes:
        if t["key"] in STRUCTURAL and t["owner_type"] in ("file", "axis"):
            name = t["value"]["data"][0]
            if t["owner_type"] == "axis":
                of_axis[t["owner"]][t["key"]] = name
            elif name is not None:
                of_file[t["key"]] = name
    return of_file, of_axis


def axis_key(model, axis, key):
    """The number of the field that a structural key names for an axis of a
    valid model, or None (section D15.3)."""
    of_file, of_axis = structural_keys(model["attributes"],
                                       len(model["axes"]))
    name = of_axis[axis].get(key, of_file.get(key))
    for i, f in enumerate(model["fields"]):
        if f["owner_type"] == "axis" and f["owner"] == axis and \
                f["name"] == name:
            return i
    return None


def file_sha256(data):
    """The hash, in text form, that the bytes of a complete file ought to have
    in their trailer (section F4.1)."""
    _need(len(data) >= HEADER_SIZE + TRAILER_SIZE, "D4", "the file is truncated")
    return _compute_hash(data).hex()


def loads(data, *, verify=True, max_decoded_size=DEFAULT_LIMIT,
          max_total_size=None, canonical=False, warnings=None):
    """Parse the bytes of a moxi file. See read()."""
    r = _Reader(bytes(data), max_decoded_size, max_total_size, warnings)
    model = r.read_model()
    if verify:
        r.verify()
    if canonical:
        r.check_canonical()
    return model


def read(path, *, verify=True, max_decoded_size=DEFAULT_LIMIT,
         max_total_size=None, canonical=False, warnings=None):
    """Read and validate a file and return its model.

    verify            recompute the hash and compare it with the one in the
                      trailer (D4.1); without this, the model has the stored
                      hash unchecked
    max_decoded_size  largest block, in bytes, that will be decoded (D17.2)
    max_total_size    most bytes that all blocks together may decode to (D17.2);
                      None is the larger of max_decoded_size and 1024 times
                      the length of the file
    canonical         also check the parts of section D16 that a reader can
                      see; a file may be valid without following them
    warnings          a list to which departures from a SHOULD, non-zero
                      reserved bytes and similar oddities are appended
    """
    with open(path, "rb") as f:
        data = f.read()
    return loads(data, verify=verify, max_decoded_size=max_decoded_size,
                 max_total_size=max_total_size, canonical=canonical,
                 warnings=warnings)


# ---------------------------------------------------------------------------
# Writer
# ---------------------------------------------------------------------------

def _shape(d, keys, what, optional=()):
    """Check that d is a dict with exactly these keys."""
    if not isinstance(d, dict):
        raise MoxiError("model", "%s is not a dict" % what)
    for k in keys:
        if k not in d and k not in optional:
            raise MoxiError("model", "%s has no %r" % (what, k))
    for k in d:
        if k not in keys:
            raise MoxiError("model", "%s has an unknown key %r" % (what, k))


def _code(table, name, what):
    if not isinstance(name, str) or name not in table:
        raise MoxiError("model", "%s: %r is not one of %s"
                        % (what, name, ", ".join(table)))
    return table[name]


def _int(v, what):
    if type(v) is not int:
        raise MoxiError("model", "%s: %r is not an integer" % (what, v))
    return v


def _flag(v, what):
    if type(v) is not bool:
        raise MoxiError("model", "%s: %r is not a bool" % (what, v))
    return int(v)


def _list(v, what):
    if not isinstance(v, (list, tuple)):
        raise MoxiError("model", "%s is not a list" % what)
    return v


class _Writer:
    """Turns a model into bytes. It checks the shape of the model; the rules
    of the format are checked by reading the result back (see dumps())."""

    def __init__(self, codec, level):
        if codec not in ("zstd", "none"):
            raise ValueError("codec must be 'zstd' or 'none'")
        self.codec, self.level = codec, level
        self.out = bytearray(MAGIC + bytes(VERSION) + bytes(5))
        self.records = {t: [] for t in S_RECORD}
        self.names = {t: [] for t in NAMED}

    def block_descriptor(self, data, filt=0, item=1):
        self.out += bytes(_align8(len(self.out)) - len(self.out))
        stored, codec = data, 0
        if not data or self.codec == "none":
            filt, item = 0, 1
        else:
            work = data
            if filt == 2:
                work = _delta(work, item)
            if filt:
                work = _shuffle(work, item)
            packed = _zstd_compress(work, self.level)
            if len(packed) < len(data):
                stored, codec = packed, 1
            else:
                filt, item = 0, 1
        d = (len(self.out), len(stored), len(data), zlib.crc32(stored), codec,
             filt, item, 0)
        self.out += stored
        return d

    def add_block(self, data, filt=0, item=1):
        self.records[T_BLOCK].append(self.block_descriptor(data, filt, item))
        return len(self.records[T_BLOCK]) - 1

    def add_record(self, tid, name, what, *record):
        if not isinstance(name, str):
            raise MoxiError("model", "%s: %r is not a string" % (what, name))
        try:
            raw = name.encode("utf-8")
        except UnicodeEncodeError:
            raise MoxiError("D2", "%s: %r is not valid Unicode text"
                            % (what, name)) from None
        _need(b"\0" not in raw, "D2", "%s: %r contains a zero byte", what, name)
        self.names[tid].append(raw)
        self.records[tid].append(record)

    def add_array(self, type_, data, what, logical="none", flags=0, param=0,
                  child=None, sorted_ints=False):
        """Append an array and return its number. `child` is a function that
        appends the child; it runs after this array has its number."""
        tcode = _code(TYPE_CODES, type_, what)
        lcode = _code(LOGICAL_CODES, logical, what)
        data = _list(data, what)
        n = len(data)
        present = [v is not None for v in data]
        nulls = n - sum(present)
        number = len(self.records[T_ARRAY])
        self.records[T_ARRAY].append(None)
        validity = extra = kid = NONE
        if nulls:
            validity = self.add_block(_bits_to_bytes(present))
        if type_ == "bool":
            for v in data:
                if v is not None and type(v) is not bool:
                    raise MoxiError("model", "%s: %r is not a bool" % (what, v))
            block = self.add_block(_bits_to_bytes(data))
        elif type_ in ("string", "list"):
            if type_ == "string":
                raw = []
                for v in data:
                    if v is not None and not isinstance(v, str):
                        raise MoxiError("model", "%s: %r is not a string"
                                        % (what, v))
                    try:
                        raw.append((v or "").encode("utf-8"))
                    except UnicodeEncodeError:
                        raise MoxiError("D2", "%s: %r is not valid Unicode text"
                                        % (what, v)) from None
                sizes = map(len, raw)
            else:
                sizes = [0 if v is None else _int(v, what) for v in data]
                if any(v < 0 for v in sizes):
                    raise MoxiError("model", "%s: negative list size" % what)
            offsets = [0, *accumulate(sizes)]
            block = self.add_block(struct.pack("<%dQ" % (n + 1), *offsets),
                                   2, 8)
            if type_ == "string":
                extra = self.add_block(b"".join(raw))
        else:
            _, letter, width = _NUMERIC[type_]
            is_float = type_ in FLOATS
            for v in data:
                if v is None or type(v) is int or (is_float and
                                                   type(v) is float):
                    continue
                raise MoxiError("model", "%s: %r is not a %s value"
                                % (what, v, type_))
            fmt = "<%d%s" % (n, letter)
            try:
                raw = struct.pack(fmt, *(0 if v is None else v for v in data))
            except (struct.error, OverflowError):
                raise MoxiError("D7.2", "%s: a value does not fit in %s"
                                % (what, type_)) from None
            if is_float and any(v is not None and v == v and v != w for v, w
                                in zip(data, struct.unpack(fmt, raw))):
                raise MoxiError("D16.3", "%s: a value is not exactly "
                                "representable as %s" % (what, type_))
            if width == 1:
                block = self.add_block(raw)
            else:
                block = self.add_block(raw, 2 if sorted_ints else 1, width)
        if child:
            kid = child()
        self.records[T_ARRAY][number] = (
            tcode, lcode, flags, validity, block, extra, kid, param, n, nulls)
        return number

    def model_array(self, a, what, sorted_ints=False):
        if a is None:
            return NONE
        if not isinstance(a, dict):
            raise MoxiError("model", "%s is not an array" % what)
        keys = ["type", "logical", "data"]
        logical, flags, param, child = a.get("logical"), 0, 0, None
        if logical == "enum":
            keys += ["ordered", "levels"]
        elif logical == "ref":
            keys += ["axis"]
        if a.get("type") == "list":
            keys += ["child"]
        _shape(a, keys, what)
        if logical == "enum":
            flags = _flag(a["ordered"], what)

            def child():
                return self.add_array("string", a["levels"], what + ": levels")
        elif logical == "ref":
            param = _int(a["axis"], what)
        if a["type"] == "list":
            if a["child"] is None:
                raise MoxiError("D7.2", "%s: a list needs a child" % what)
            if isinstance(a["child"], dict) and a["child"].get("type") == \
                    "list":
                raise MoxiError("D7.2", "%s: a list of lists" % what)

            def child():
                return self.model_array(a["child"], what + ": child")
        return self.add_array(a["type"], a["data"], what, logical, flags,
                              param, child, sorted_ints)

    def build(self, model):
        _shape(model, _ORDER["model"], "the model", ("sha256",))
        if list(_list(model["version"], "version")) != list(VERSION):
            raise MoxiUnsupported("cannot write version %r"
                                  % (model["version"],))
        # Arrays are numbered in the order in which the object tables refer to
        # them, and a child directly after its parent (section D16.2 leaves
        # the numbering to the writer).
        for i, x in enumerate(_list(model["axes"], "axes")):
            what = "axis %d" % i
            _shape(x, ("name", "feature", "ids"), what)
            ids = self.add_array("string", x["ids"], what + ": ids")
            self.add_record(T_AXIS, x["name"], what,
                            _flag(x["feature"], what), b"", ids,
                            len(x["ids"]))
        for i, f in enumerate(_list(model["fields"], "fields")):
            what = "field %d" % i
            _shape(f, ("name", "owner_type", "owner", "values", "reason"),
                   what)
            if f["values"] is None:
                raise MoxiError("D9.1", "%s has no values" % what)
            self.add_record(
                T_FIELD, f["name"], what,
                _code(OWNER_CODES, f["owner_type"], what), b"",
                _int(f["owner"], what),
                self.model_array(f["values"], what + ": values"),
                self.model_array(f["reason"], what + ": reason"))
        for i, m in enumerate(_list(model["matrices"], "matrices")):
            self.add_matrix(m, "matrix %d" % i)
        for i, t in enumerate(_list(model["trees"], "trees")):
            what = "tree %d" % i
            _shape(t, ("name", "axis", "rooted", "parent", "length", "label",
                       "support"), what)
            if t["parent"] is None:
                raise MoxiError("D11.1", "%s has no parent array" % what)
            parent = self.model_array(t["parent"], what + ": parent", True)
            self.add_record(
                T_TREE, t["name"], what, _int(t["axis"], what),
                _flag(t["rooted"], what), len(t["parent"]["data"]), parent,
                self.model_array(t["length"], what + ": length"),
                self.model_array(t["label"], what + ": label"),
                self.model_array(t["support"], what + ": support"))
        for i, h in enumerate(_list(model["hierarchies"], "hierarchies")):
            what = "hierarchy %d" % i
            _shape(h, ("name", "axis", "levels"), what)
            first = len(self.records[T_LEVEL])
            for lv in _list(h["levels"], what):
                _shape(lv, ("field", "confidence"), what + ": level")
                conf = lv["confidence"]
                self.records[T_LEVEL].append((
                    _int(lv["field"], what),
                    NONE if conf is None else _int(conf, what)))
            self.add_record(T_HIERARCHY, h["name"], what,
                            _int(h["axis"], what), first, len(h["levels"]), 0)
        for i, t in enumerate(_list(model["attributes"], "attributes")):
            what = "attribute %d" % i
            _shape(t, ("key", "owner_type", "owner", "scalar", "value"), what)
            if t["value"] is None:
                raise MoxiError("D13", "%s has no value" % what)
            self.add_record(
                T_ATTR, t["key"], what,
                _code(OWNER_CODES, t["owner_type"], what),
                _flag(t["scalar"], what), b"", _int(t["owner"], what),
                self.model_array(t["value"], what + ": value"), 0)
        return self.finish()

    def add_matrix(self, m, what):
        _shape(m, ("name", "row_axis", "col_axis", "row_map", "col_map",
                   "n_rows", "n_cols", "elem_type", "layout",
                   "implicit_missing", "symmetric", "chunks"), what)
        elem = _code(TYPE_CODES, m["elem_type"], what)
        if elem > 11:
            raise MoxiError("D10.1", "%s: elem_type %s" % (what,
                                                          m["elem_type"]))
        row_map = self.model_array(m["row_map"], what + ": row_map", True)
        if _flag(m["symmetric"], what) and row_map != NONE and \
                m["col_map"] == m["row_map"]:
            col_map = row_map       # section D10.1: one array serves both sides
        else:
            col_map = self.model_array(m["col_map"], what + ": col_map", True)
        if m["layout"] not in LAYOUTS:
            raise MoxiError("model", "%s: layout %r" % (what, m["layout"]))
        flags = (LAYOUTS.index(m["layout"]) * SPARSE
                 | _flag(m["implicit_missing"], what) * IMPLICIT_MISSING
                 | _flag(m["symmetric"], what) * SYMMETRIC)
        n_cols = _int(m["n_cols"], what)
        chunks = _list(m["chunks"], what + ": chunks")
        first = len(self.records[T_CHUNK])
        row = total = 0
        for k, c in enumerate(chunks):
            w = "%s, chunk %d" % (what, k)
            _shape(c, ("row_count", "offsets", "indices", "values"), w)
            values = indices = offsets = NONE
            if c["values"] is not None:
                cells = _list(c["values"], w)
                if m["layout"] == "sparse":
                    if m["implicit_missing"]:
                        if None in cells:
                            raise MoxiError("F10.2", "%s: a missing cell cannot "
                                            "be stored" % w)
                    elif any(v is not None and is_zero(v) for v in cells):
                        raise MoxiError("F10.2", "%s: a zero cell cannot be "
                                        "stored: it would be missing" % w)
                    none = False if m["elem_type"] == "bool" else 0
                    cells = [none if v is None else v for v in cells]
                values = self.add_array(m["elem_type"], cells, w + ": values")
                total += len(c["values"])
            elif c["indices"] is not None:
                total += len(_list(c["indices"], w))
            if c["indices"] is not None:
                indices = self.add_array("uint32", c["indices"],
                                         w + ": indices", sorted_ints=True)
            if c["offsets"] is not None:
                offsets = self.add_array("uint64", c["offsets"],
                                         w + ": offsets", sorted_ints=True)
            count = _int(c["row_count"], w)
            self.records[T_CHUNK].append((row, count, values, indices,
                                          offsets, 0))
            row += count
        self.add_record(
            T_MATRIX, m["name"], what, _int(m["row_axis"], what),
            _int(m["col_axis"], what), row_map, col_map,
            _int(m["n_rows"], what), n_cols, total, first, len(chunks), elem,
            flags, bytes(6))

    def finish(self):
        names = b"".join(s + b"\0" for t in NAMED for s in self.names[t])
        bodies = {T_NAMES: (1, len(names), names)}
        for tid, recs in self.records.items():
            s = S_RECORD[tid]
            try:
                body = b"".join(s.pack(*r) for r in recs)
            except struct.error:
                raise MoxiError("model", "a number in the %s table is out of "
                                "range" % TABLE_NAMES[tid]) from None
            bodies[tid] = (s.size, len(recs), body)
        d = bytearray(struct.pack("<II", len(bodies), 0))
        offset, tail = 8 + 24 * len(bodies), bytearray()
        for tid in sorted(bodies):
            size, count, body = bodies[tid]
            d += S_TABLE.pack(tid, 1, size, count, offset + len(tail))
            tail += body + bytes(_align8(len(body)) - len(body))
        desc = self.block_descriptor(bytes(d + tail))
        self.out += bytes(_align8(len(self.out)) - len(self.out))
        self.out += S_BLOCK.pack(*desc)
        self.out += struct.pack("<Q", len(self.out) + 8 + 8 + HASH_SIZE)
        self.out += END_MAGIC
        self.out += hashlib.sha256(self.out).digest()
        return bytes(self.out)


def _build(model, *, codec="zstd", level=9):
    """Serialise a model without checking the rules of the format."""
    return _Writer(codec, level).build(model)


def _same(a, b):
    """Model equality with NaN equal to NaN, 0.0 distinct from -0.0, True
    distinct from 1, and lists equal to tuples."""
    if isinstance(a, dict):
        return isinstance(b, dict) and a.keys() == b.keys() and \
            all(_same(a[k], b[k]) for k in a)
    if isinstance(a, (list, tuple)):
        return isinstance(b, (list, tuple)) and len(a) == len(b) and \
            all(map(_same, a, b))
    if isinstance(a, float) or isinstance(b, float):
        if isinstance(a, bool) or isinstance(b, bool) or \
                not isinstance(a, (int, float)) or \
                not isinstance(b, (int, float)):
            return False
        if a != a or b != b:
            return a != a and b != b
        return a == b and math.copysign(1, a) == math.copysign(1, b)
    return type(a) is type(b) and a == b


def _type_in_words(a):
    if a["type"] == "list":
        return "list of " + _type_in_words(a["child"])
    return a["type"] if a["logical"] == "none" else a["logical"]


def _all_inputs(values):
    """Are the elements of all lists of the column `inputs` hashes?"""
    return _all_hashes(values["child"]["data"])


def _check_keys(model):
    """Section D16.6: rules on attributes and the history that bind only
    writers."""
    for f in model["fields"]:
        _need((f["owner_type"], f["name"]) != ("history", "inputs") or
              _all_inputs(f["values"]), "D16.6", "the column 'inputs' of the "
              "history holds something other than hashes in text form")
    for i, t in enumerate(model["attributes"]):
        what = "attribute %d" % i
        _need((t["owner_type"], t["key"]) != ("file", "sha256"), "D4.1",
              "%s: the hash of a file is not an attribute", what)
        _need((t["owner_type"], t["key"]) != ("file", "derived_from") or
              _all_hashes(t["value"]["data"]), "D16.6", "%s: 'derived_from' "
              "holds something other than hashes in text form", what)


def _all_hashes(values):
    return all(isinstance(v, str) and _HASH.fullmatch(v) for v in values)


def _file_attribute(attributes, key):
    for t in attributes:
        if t["owner_type"] == "file" and t["key"] == key:
            return t
    return None


def _set_file_attribute(attributes, key, value, scalar=True):
    """Put a file attribute into its place in the sorted list."""
    attributes[:] = [t for t in attributes
                     if (t["owner_type"], t["key"]) != ("file", key)]
    at = 0          # after the file's smaller keys; the file comes first
    while (at < len(attributes) and attributes[at]["owner_type"] == "file" and
           str(attributes[at]["key"]) < key):
        at += 1
    attributes.insert(at, {"key": key, "owner_type": "file", "owner": 0,
                           "scalar": scalar, "value": value})


def _open_model(model):
    """Check the outer shape of a model; return a copy of its attributes."""
    _shape(model, _ORDER["model"], "the model", ("version", "sha256"))
    attributes = list(_list(model["attributes"], "attributes"))
    for i, t in enumerate(attributes):
        _shape(t, ("key", "owner_type", "owner", "scalar", "value"),
               "attribute %d" % i)
    return attributes


def complete(model):
    """Return the model with what a writer has to supply (section D16.6): the
    version, the current time as `file_written`, and the name of this program
    as `file_writer`. The result has no `sha256`, because that follows from the
    bytes of the file.

    Values that are present are kept, right or wrong; a wrong one is refused
    later. The argument is not modified, but the result shares its parts."""
    attributes = _open_model(model)
    for key, make in (
            ("file_written", lambda: array(
                "int64", [time.time_ns() // 1000], "datetime")),
            ("file_writer", lambda: array("string", [WRITER]))):
        if not _file_attribute(attributes, key):
            _set_file_attribute(attributes, key, make())
    model = {"version": list(VERSION), **model, "attributes": attributes}
    model.pop("sha256", None)
    return model


def derive(parents, model):
    """Prepare a model that was made from existing files for writing as a new
    file (section U4.5). `parents` is the model that read() returned for the
    old file, or a list of them when several were merged. `model` is the new
    content, often a changed copy of a parent.

    In the result, `derived_from` lists the hash of each parent, in the order
    given. It replaces the one that `model` may have copied from a parent. The
    attributes `file_written` and `file_writer` are gone, so that the writer
    supplies new ones, and so is a `file_author` that is the same as that of a
    parent, since it describes the parent's file. All other attributes stay as
    `model` has them, `identifier` and the `data_` keys included. No argument is
    modified. To set any of the removed ones yourself, add them to the result.
    """
    if isinstance(parents, dict):
        parents = [parents]
    _need(parents, "U4.5", "no parent is given")
    line, authors = [], []
    for parent in parents:
        old = _file_attribute(_open_model(parent), "file_author")
        if old:
            authors.append(old)
        v = parent.get("sha256")
        _need(isinstance(v, str) and _HASH.fullmatch(v), "F4.1", "a parent has "
              "no hash: it is not a model that read() or write() returned")
        if v not in line:
            line.append(v)
    attributes = [t for t in _open_model(model)
                  if t["owner_type"] != "file" or
                  (t["key"] not in REQUIRED and t not in authors)]
    _set_file_attribute(attributes, "derived_from", array("string", line),
                        scalar=False)
    model = {**model, "attributes": attributes}
    model.pop("sha256", None)
    return model


def _holds(type, v):
    """Can a number be stored exactly as this type?"""
    if type.startswith("float"):
        return type == "float64" or math.isnan(v) or math.isinf(v) or (
            abs(v) < 2.0 ** 128 and struct.unpack("<f", struct.pack(
                "<f", v))[0] == v)
    bits = int(type.lstrip("uint"))
    low, high = (0, 2 ** bits) if type[0] == "u" else (
        -2 ** (bits - 1), 2 ** (bits - 1))
    return v == v and low <= v < high and v == int(v)


def add_step(model, **step):
    """Return the model with one more row at the end of its history (section
    U3.6). `step` has a value for any of the registered columns: strings; lists
    of strings for `citations` and `inputs`; for `time` the microseconds since
    1970; and for `duration` a number of seconds. What is left out or None is a
    missing value, and an empty list is an empty list.

    A column that is new comes after the others and has missing values in the
    rows before. Columns that the step says nothing about, the user's own
    included, get a missing value. A `duration` that does not fit the type of
    its column turns that into float64. The argument is not modified."""
    step = {k: v for k, v in step.items() if v is not None}
    _need(step, "model", "a step that says nothing")
    for k in step:
        _need(k in HISTORY_TYPES, "model", "%r is not a registered column", k)
    _need(_all_hashes(step.get("inputs", [])), "D16.6",
          "the inputs of a step must be hashes in text form")
    fields = [dict(f) for f in model["fields"]]
    rows = [f for f in fields if f["owner_type"] == "history"]
    n = len(rows[0]["values"]["data"]) if rows else 0
    for name, want in HISTORY_TYPES.items():
        if name in step and all(f["name"] != name for f in rows):
            type, logical = {"datetime": ("int64", "datetime"), "string": (
                "string", "none"), "number": ("float64", "none"), "string*": (
                "list", "none")}[want]
            rows.append({"name": name, "owner_type": "history", "owner": 0,
                         "values": array(type, [None] * n, logical, child=(
                             array("string", []) if type == "list" else None)),
                         "reason": None})
            fields.append(rows[-1])
    for f in rows:
        a, v = dict(f["values"]), step.get(f["name"])
        _need(v is None or not _wrong_column(HISTORY_TYPES[f["name"]], a),
              "D14", "the column %r has another type", f["name"])
        if v is not None and a["type"] == "list":
            a["child"] = {**a["child"], "data": a["child"]["data"] + list(v)}
            v = len(v)
        elif v is not None and f["name"] == "duration" and                 not _holds(a["type"], v):
            _need(all(x is None or x != x or float(x) == x
                      for x in a["data"]), "model",
                  "float64 cannot hold the durations before")
            a["type"] = "float64"
            a["data"] = [None if x is None else float(x) for x in a["data"]]
        if v is not None and a["type"] in _NUMERIC and f["name"] != "time":
            v = math.nan if v != v else float(v) if a["type"].startswith(
                "float") else int(v)
        a["data"] = a["data"] + [v]
        f["values"] = a
        if f["reason"] is not None:
            f["reason"] = {**f["reason"], "data": f["reason"]["data"] + [None]}
    model = {**model, "fields": fields}
    model.pop("sha256", None)
    return model


def _finish(model, codec, level):
    """Complete a model, write it, and read it back. Returns both."""
    model = complete(model)
    data = _build(model, codec=codec, level=level)
    back = loads(data, max_decoded_size=1 << 64, max_total_size=1 << 80,
                 canonical=True)
    ident = back.pop("sha256")
    if not _same(back, model):
        raise MoxiError("model", "the model does not survive a round trip")
    _check_keys(model)
    return {"version": model["version"], "sha256": ident, **model}, data


def dumps(model, *, codec="zstd", level=9):
    """Return the bytes of a file holding the model. See write()."""
    return _finish(model, codec, level)[1]


def write(model, path, *, codec="zstd", level=9):
    """Write a model to a file and return the model as it was written.

    That is complete(model) with the hash of the new file as `sha256`. One
    in the argument is ignored: it cannot be chosen (section D4.1). The
    argument is not modified. read(path) == write(model, path) holds for every
    valid model.

    For content that was changed after reading, pass the model through
    derive() first.

    The bytes are built in memory and read back with the validating reader
    before anything is written, so a model that would make an invalid file
    raises MoxiError and leaves the path untouched.
    """
    model, data = _finish(model, codec, level)
    with open(path, "wb") as f:
        f.write(data)
    return model


# ---------------------------------------------------------------------------
# Helpers for building and using models
# ---------------------------------------------------------------------------

def array(type, data, logical="none", *, levels=None, ordered=False,
          axis=None, child=None):
    """Build the model of an array (see README.md)."""
    a = {"type": type, "logical": logical}
    if logical == "enum":
        a["ordered"] = ordered
        a["levels"] = list(levels)
    elif logical == "ref":
        a["axis"] = axis
    a["data"] = list(data)
    if type == "list":
        a["child"] = child
    return a


def make_matrix(name, row_axis, col_axis, cells, elem_type, *, n_cols=None,
                layout=None, symmetric=False, row_map=None, col_map=None,
                omit_values=False, max_entries=CHUNK_ENTRIES,
                implicit_missing=None):
    """Build the model of a matrix from `cells`, a list of rows of values in
    which None is missing. layout None applies the rule of section D16.4, which
    also chooses what a sparse matrix leaves out: its missing cells with
    implicit_missing, and otherwise its zeros. Either can be given; a layout
    without it, or with None, leaves out the zeros.
    Chunks close as section D16.5 recommends, at max_entries. omit_values
    leaves out the values of sparse bool chunks in which all are true."""
    if n_cols is None:
        n_cols = len(cells[0]) if cells else 0
    rows = [r[:i + 1] if symmetric else r for i, r in enumerate(cells)]
    stored = {}             # by implicit value, the cells that are stored
    for missing in (False, True):
        stored[missing] = [
            [(c, v) for c, v in enumerate(r)
             if (v is not None if missing else v is None or not is_zero(v))]
            for r in rows]
    n = {k: sum(map(len, v)) for k, v in stored.items()}
    if implicit_missing is None:
        implicit_missing = layout is None and n[True] < n[False]
    if layout is None:
        size = 1 if elem_type == "bool" else _NUMERIC[elem_type][2]
        layout = "sparse" if (
            n[implicit_missing] * (size + 4) + 8 * (len(rows) + 1)
            < sum(map(len, rows)) * size) else "dense"
        implicit_missing = implicit_missing and layout == "sparse"
    entries = stored[implicit_missing]
    counts = [len(r) for r in (entries if layout == "sparse" else rows)]
    chunks, i = [], 0
    while i < len(rows):
        j, total = i + 1, counts[i]
        while j < len(rows) and total + counts[j] <= max_entries:
            total += counts[j]
            j += 1
        c = {"row_count": j - i, "offsets": None, "indices": None}
        if layout == "sparse":
            c["offsets"] = [0, *accumulate(counts[i:j])]
            c["indices"] = [x for r in entries[i:j] for x, _ in r]
            c["values"] = [v for r in entries[i:j] for _, v in r]
            if omit_values and elem_type == "bool" and \
                    all(c["values"]):
                c["values"] = None
        else:
            c["values"] = [v for r in rows[i:j] for v in r]
        chunks.append(c)
        i = j
    return {"name": name, "row_axis": row_axis, "col_axis": col_axis,
            "row_map": row_map, "col_map": col_map, "n_rows": len(rows),
            "n_cols": n_cols, "elem_type": elem_type, "layout": layout,
            "implicit_missing": implicit_missing, "symmetric": symmetric, "chunks": chunks}


def default_matrix(model):
    """The matrix to use when the caller names none (section D17.4)."""
    for t in model["attributes"]:
        if t["owner_type"] == "file" and t["key"] == "default":
            name = t["value"]["data"][0]
            return next(m for m in model["matrices"] if m["name"] == name)
    if len(model["matrices"]) == 1:
        return model["matrices"][0]
    raise MoxiError("D17.4", "the file has %d matrices and names no default; "
                    "say which one you want" % len(model["matrices"]))


def matrix_cells(m):
    """Expand a matrix model to a list of full rows; None is missing."""
    zero = False if m["elem_type"] == "bool" else \
        0.0 if m["elem_type"] in FLOATS else 0
    cells, r = [], 0
    for c in m["chunks"]:
        pos = 0
        for k in range(c["row_count"]):
            row = [None if m["implicit_missing"] else zero] * m["n_cols"]
            if m["layout"] == "sparse":
                for e in range(c["offsets"][k], c["offsets"][k + 1]):
                    row[c["indices"][e]] = \
                        True if c["values"] is None else c["values"][e]
            else:
                n = r + 1 if m["symmetric"] else m["n_cols"]
                row[:n] = c["values"][pos:pos + n]
                pos += n
            cells.append(row)
            r += 1
    if m["symmetric"]:
        for i, row in enumerate(cells):
            for j in range(i):
                cells[j][i] = row[j]
    return cells


# ---------------------------------------------------------------------------
# JSON
# ---------------------------------------------------------------------------

_ESCAPES = {i: "\\u%04x" % i for i in range(32)}
_ESCAPES.update({ord('"'): '\\"', ord("\\"): "\\\\"})

# Key order. Keys absent from a model (levels, axis, child) are not printed.
_ORDER = {
    "model": ("version", "sha256", "axes", "fields", "matrices", "trees",
              "hierarchies", "attributes"),
    "axes": ("name", "feature", "ids"),
    "fields": ("name", "owner_type", "owner", "values", "reason"),
    "matrices": ("name", "row_axis", "col_axis", "row_map", "col_map",
                 "n_rows", "n_cols", "elem_type", "layout",
                 "implicit_missing", "symmetric", "chunks"),
    "chunks": ("row_count", "offsets", "indices", "values"),
    "trees": ("name", "axis", "rooted", "parent", "length", "label",
              "support"),
    "hierarchies": ("name", "axis", "levels"),
    "levels": ("field", "confidence"),
    "attributes": ("key", "owner_type", "owner", "scalar", "value"),
    "array": ("type", "logical", "ordered", "levels", "axis", "data",
              "child"),
}


def _scalar_json(v):
    if v is None:
        return "null"
    if v is True:
        return "true"
    if v is False:
        return "false"
    if isinstance(v, str):
        return '"' + v.translate(_ESCAPES) + '"'
    if isinstance(v, float):
        if v != v:
            return '"NaN"'
        if v in (math.inf, -math.inf):
            return '"Infinity"' if v > 0 else '"-Infinity"'
        return "%.17g" % v
    return "%d" % v


def _emit(out, obj, kind, indent):
    pad = "  " * (indent + 1)
    out.append("{\n")
    keys = [k for k in _ORDER[kind] if k in obj]
    for i, k in enumerate(keys):
        v = obj[k]
        out.append('%s"%s": ' % (pad, k))
        if isinstance(v, dict):
            _emit(out, v, "array", indent + 1)
        elif not isinstance(v, (list, tuple)):
            out.append(_scalar_json(v))
        elif v and isinstance(v[0], dict):
            out.append("[\n")
            for j, x in enumerate(v):
                out.append(pad + "  ")
                _emit(out, x, k, indent + 2)
                out.append(",\n" if j + 1 < len(v) else "\n")
            out.append(pad + "]")
        else:
            out.append("[" + ",".join(map(_scalar_json, v)) + "]")
        out.append(",\n" if i + 1 < len(keys) else "\n")
    out.append("  " * indent + "}")


def to_json(model):
    """The canonical JSON text of a model that read() returned."""
    out = []
    _emit(out, model, "model", 0)
    out.append("\n")
    return "".join(out)


# ---------------------------------------------------------------------------
# Command line
# ---------------------------------------------------------------------------

def main(argv=None):
    import argparse
    p = argparse.ArgumentParser(prog="moxiref.py", description="Independent "
                                "reader for moxi files, version 0.3.")
    sub = p.add_subparsers(dest="command", required=True)
    c = sub.add_parser("check", help="validate a file")
    c.add_argument("--canonical", action="store_true",
                   help="also check the determinism rules of section D16")
    d = sub.add_parser("dump", help="print the content as canonical JSON")
    for s in (c, d):
        s.add_argument("--max-decoded-size", type=int, default=DEFAULT_LIMIT,
                       help="refuse blocks that decode to more bytes")
        s.add_argument("--max-total-size", type=int, default=None,
                       help="refuse files that decode to more bytes in all")
        s.add_argument("--no-verify", action="store_true",
                       help="do not recompute the hash of the file")
        s.add_argument("file")
    args = p.parse_args(argv)
    warnings = []
    try:
        model = read(args.file, verify=not args.no_verify,
                     max_decoded_size=args.max_decoded_size,
                     max_total_size=args.max_total_size,
                     canonical=getattr(args, "canonical", False),
                     warnings=warnings)
    except (MoxiError, OSError) as e:
        word = "unsupported" if isinstance(e, MoxiUnsupported) else \
            "too large" if isinstance(e, MoxiLimit) else \
            "cannot be read" if isinstance(e, OSError) else "invalid"
        print("%s: %s: %s" % (args.file, word, e), file=sys.stderr)
        return 1
    if args.command == "check":
        for w in warnings:
            print("%s: warning: %s" % (args.file, w), file=sys.stderr)
        print("%s: valid" % args.file)
    else:
        sys.stdout.buffer.write(to_json(model).encode("utf-8"))
        sys.stdout.buffer.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main())
