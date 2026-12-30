"""Tests `moxi export --all` and `moxi create --from` on random files.

    python c/cli/tests/check_roundtrip.py MOXI [--count N] [--seed N] [FILE ...]

Without FILE, files are generated with the independent implementation in
tools/pyref. Together they hold everything that the format can hold: all
types, missing values and reasons for them, lists, axes of every role, the
structural keys, maps, chunks, symmetric and bool matrices, trees that Newick
text cannot hold, attributes of every owner, and names and values that are
awkward in a text file.

For every file, the folder that `export --all` writes is read back, and

  - with --reencode, `moxi dump` prints the same but for the hash;
  - without it, the only other differences are in the attributes that
    describe the file: derived_from, file_author, file_writer, file_written;
  - exporting the new file gives the same folder again.

Works with Python 3.10 or later and needs no zstd.
"""

import argparse
import filecmp
import json
import os
import random
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))))
sys.path.insert(0, os.path.join(ROOT, "tools", "pyref"))
import moxiref as mx  # noqa: E402

TEXTS = ["", "NA", " a ", "a\tb", "x\ny", "r\r\ns", '"q"', 'q"r', "#c", "=x",
         "k=v", "a/b", "a\\b", "\\", ";", "a;b", "[x]", "]", "(y)", ")", "NaN",
         "1", "007", "true", "2020-01-01", "95", "57387", "85.2/97", "0.9:foo",
         "120:x", "it's", "''", "\u65e5\u672c", "\x01\x7f", "{json", "node",
         "\\NA", "a_b", "a b", "[&support=5]", "-", "nan", "x" * 300,
         "#moxi:types", "\u00a0", "a,b", "Taxon", "taxonomy", "10%", "..", "A"]
INTS = {"int8": (-128, 127), "int16": (-2**15, 2**15 - 1),
        "int32": (-2**31, 2**31 - 1), "int64": (-2**63, 2**63 - 1),
        "uint8": (0, 255), "uint16": (0, 65535), "uint32": (0, 2**32 - 1),
        "uint64": (0, 2**64 - 1)}
FLOATS = [0.0, -0.0, 1.0, 0.5, 100.0, -3.25, 1e300, 5e-324, 1 / 3, 1e15, 1e16,
          float("inf"), float("-inf"), 123456789.123, 2.0**53]
FLOATS32 = [0.0, -0.0, 1.0, 0.5, 100.0, -3.25, 0.10000000149011612,
            float("inf"), float("-inf"), 3.4028234663852886e+38,
            1.401298464324817e-45, 16777216.0]
OWN_KEYS = {
    "file": {"title": "s", "comment": "s", "data_owner": "S",
             "file_author": "S", "identifier": "s"},
    "axis": {"feature_type": "s", "target_gene": "s"},
    "field": {"unit": "s", "tz": "s"},
    "matrix": {"value_type": "s", "depth": "n", "run_date": "d"},
    "tree": {"method": "s", "source": "s"},
    "hierarchy": {"version": "s", "classifier": "s"},
}


class Maker:
    def __init__(self, seed):
        self.r = random.Random(seed)
        self.axes = []
        self.keys = {}      # the structural keys of each axis

    def names(self, n, stem):
        """Different, non-empty texts."""
        out = []
        while len(out) < n:
            s = self.r.choice(TEXTS) if self.r.random() < 0.4 else \
                "%s%d" % (stem, self.r.randrange(10 * n + 10))
            if s and s not in out:
                out.append(s)
        return out

    def number(self, type):
        if type == "bool":
            return self.r.random() < 0.5
        if type in INTS:
            low, high = INTS[type]
            return self.r.choice([low, high, 0, 1, high // 2,
                                  self.r.randint(low, high)])
        if self.r.random() < 0.1:
            return mx.math.nan
        if type == "float32":
            return self.r.choice(FLOATS32 + [float(self.r.randrange(4096)) / 8])
        return self.r.choice(FLOATS + [self.r.random()])

    def array(self, n, kind=None, missing=None, lists=True):
        r = self.r
        if missing is None:
            missing = r.choice([0, 0, 0.3, 1])
        kind = kind or r.choice(
            [*INTS, "bool", "float32", "float64", "string", "string", "enum",
             "enum", "date", "datetime", "ref"] + ["list"] * lists)
        gone = [r.random() < missing for _ in range(n)]

        def fill(make):
            return [None if g else make() for g in gone]
        if kind == "list":
            sizes = fill(lambda: r.choice([0, 1, 1, 2, 3]))
            child = self.array(sum(x or 0 for x in sizes), lists=False)
            return mx.array("list", sizes, child=child)
        if kind == "enum":
            levels = [] if missing == 1 or n == 0 else r.sample(
                TEXTS, r.randint(1, 8))
            type = r.choice(["uint8", "uint8", "uint16", "uint32"])
            return mx.array(type, fill(lambda: r.randrange(len(levels))),
                            "enum", levels=levels, ordered=r.random() < 0.5)
        if kind == "date":
            return mx.array("int32", fill(lambda: self.number("int32")
                                          if r.random() < 0.3 else
                                          r.randint(-40000, 40000)), "date")
        if kind == "datetime":
            return mx.array("int64", fill(
                lambda: self.number("int64") if r.random() < 0.3 else
                r.randint(-10**15, 10**15)), "datetime")
        if kind == "ref":
            ax = r.randrange(len(self.axes))
            size = len(self.axes[ax]["ids"])
            if size == 0:
                gone[:] = [True] * n
            return mx.array("uint32", fill(lambda: r.randrange(size)), "ref",
                            axis=ax)
        if kind == "string":
            return mx.array("string", fill(lambda: r.choice(TEXTS)))
        return mx.array(kind, fill(lambda: self.number(kind)))

    def fields(self, owner_type, owner, n):
        r, out = self.r, []
        for name in self.names(r.randrange(5), "field"):
            values = self.array(n)
            reason = None
            if name == "run_date":
                continue
            if r.random() < 0.3:
                reason = self.array(n, "enum", 0.5)
                for i, v in enumerate(values["data"]):
                    if v is not None:
                        reason["data"][i] = None
            out.append({"name": name, "owner_type": owner_type,
                        "owner": owner, "values": values, "reason": reason})
        return out

    def keyed(self, axis):
        """Fields that structural keys name, and those keys: whose the entries
        are, and when."""
        r, x = self.r, self.axes[axis]
        n, fields, keys = len(x["ids"]), [], {}

        def add(key, name, values):
            keys[key] = name
            fields.append({"name": name, "owner_type": "axis", "owner": axis,
                           "values": values, "reason": None})

        def refs(to):
            size = len(self.axes[to]["ids"])
            return mx.array("uint32", [r.randrange(size) if size else None
                                       for _ in range(n)], "ref", axis=to)
        who = [i for i, a in enumerate(self.axes) if a["role"] == "subject"]
        if who and r.random() < 0.7:
            add("subject_key", "of whom", refs(r.choice(who)))
        if r.random() < 0.5:
            t = r.choice(["int8", "uint64", "float32", "date", "datetime",
                          "enum"])
            add("time_key", "when", self.array(n, t))
        if r.random() < 0.4:
            others = [i for i, a in enumerate(self.axes) if a["role"] == "other"]
            add("batch_key", "run", refs(r.choice(others)) if others and
                r.random() < 0.3 else self.array(n, r.choice(["string", "enum"])))
        for key in ("subject_key", "time_key", "batch_key"):  # or it says that it has none
            if key not in keys and r.random() < 0.2:
                keys[key] = None
        return fields, keys

    def matrix(self, name):
        r = self.r
        row, col = r.randrange(len(self.axes)), r.randrange(len(self.axes))
        symmetric = r.random() < 0.3
        if symmetric:
            col = row

        def side(ax):
            n = len(self.axes[ax]["ids"])
            if r.random() < 0.5:
                return n, None
            at = r.sample(range(n), r.randint(0, n))
            return len(at), mx.array("uint32", at)
        n_rows, row_map = side(row)
        n_cols, col_map = side(col)
        if symmetric:
            n_cols, col_map = n_rows, row_map
        type = r.choice([*INTS, "bool", "bool", "float32", "float64"])
        layout = r.choice(["dense", "sparse"])
        implicit = layout == "sparse" and r.random() < 0.4
        zero = r.choice([0.1, 0.8])

        def cell():
            if r.random() < zero:
                return False if type == "bool" else 0
            if r.random() < (0.5 if implicit else 0.1):
                return None
            return self.number(type)
        cells = [[cell() for _ in range(n_cols)] for _ in range(n_rows)]
        if type in ("float32", "float64"):
            cells = [[v if v is None else float(v) for v in x] for x in cells]
        return mx.make_matrix(name, row, col, cells, type, n_cols=n_cols,
                              layout=layout, symmetric=symmetric,
                              implicit_missing=implicit,
                              row_map=row_map, col_map=col_map,
                              omit_values=r.random() < 0.5,
                              max_entries=r.choice([1, 7, 10**6]))

    def tree(self, name):
        r = self.r
        ax = r.randrange(len(self.axes))
        n = len(self.axes[ax]["ids"])
        top = [i for i in range(n) if r.random() < 0.9]
        parent = [None] * n
        if r.random() < 0.7:     # as Newick text numbers the nodes
            def grow(tips):
                if len(tips) == 1 and r.random() < 0.9:
                    return tips[0]
                cut = r.randint(1, len(tips))
                parts = [x for x in (tips[:cut], tips[cut:]) if x]
                if len(tips) > 3 and r.random() < 0.3:
                    parts = [[x] for x in tips]
                below = [grow(x) for x in parts]
                parent.append(None)
                for x in below:
                    parent[x] = len(parent) - 1
                return len(parent) - 1
            if top and grow(top) < n:
                parent.append(None)
                parent[top[0]] = n
        else:
            r.shuffle(top)
            while len(top) > 1 or (top and top[0] < n):
                k = r.randint(1, len(top))
                parent.append(None)
                for x in top[:k]:
                    parent[x] = len(parent) - 1
                top = top[k:] + [len(parent) - 1]
                if r.random() < 0.5:
                    r.shuffle(top)
        total, inner = len(parent), len(parent) - n
        usual = r.random() < 0.6

        def some(size, make):
            a = mx.array("float64", [None if r.random() < 0.2 else make()
                                     for _ in range(size)])
            return a if r.random() < 0.8 else None
        length = some(total, lambda: r.randrange(64) / 32 if usual
                      else self.number("float64"))
        if length:
            for i in range(n):
                if parent[i] is None and (usual or length["data"][i]
                                          is not None):
                    length["data"][i] = None if usual else 0.0
        support = some(inner, lambda: r.choice([95.0, 0.5, 100.0, 1000.0, -1.0])
                       if usual else self.number("float64"))
        label = mx.array("string", [
            None if r.random() < 0.3 else r.choice(TEXTS)
            for _ in range(inner)]) if r.random() < 0.6 else None
        return {"name": name, "axis": ax, "rooted": r.random() < 0.5,
                "parent": mx.array("uint32", [mx.NONE if p is None else p
                                              for p in parent]),
                "length": length, "label": label, "support": support}

    def attributes(self, model):
        r, out = self.r, []

        def add(kind, owner, key, scalar, value):
            out.append({"key": key, "owner_type": kind, "owner": owner,
                        "scalar": scalar, "value": value})
        sizes = [("file", 1), ("axis", len(model["axes"])),
                 ("field", len(model["fields"])),
                 ("matrix", len(model["matrices"])),
                 ("tree", len(model["trees"])),
                 ("hierarchy", len(model["hierarchies"]))]
        for kind, n in sizes:
            for i in range(n):
                keys = {}
                for key, form in OWN_KEYS[kind].items():
                    if r.random() < 0.3:
                        keys[key] = form
                for k in range(r.randrange(3)):
                    keys["lab:k%d" % k] = "any"
                for key in sorted(keys):
                    form = keys[key]
                    if form == "any":
                        scalar = r.random() < 0.5
                        add(kind, i, key, scalar, self.array(
                            1 if scalar else r.randrange(4)))
                    elif form == "S":
                        add(kind, i, key, False, self.array(2, "string", 0))
                    elif form == "n":
                        add(kind, i, key, True, self.array(1, "uint32"))
                    elif form == "d":
                        add(kind, i, key, True,
                            self.array(1, r.choice(["date", "datetime"])))
                    else:
                        a = self.array(1, "string", 0)
                        if key == "identifier" and a["data"] == [""]:
                            a["data"] = ["I"]
                        add(kind, i, key, True, a)
        for i, keys in self.keys.items():
            for key, name in keys.items():
                add("axis", i, key, True, mx.array("string", [name]))
        if model["matrices"] and r.random() < 0.5:
            add("file", 0, "default", True, mx.array(
                "string", [r.choice(model["matrices"])["name"]]))
        add("file", 0, "file_written", True, mx.array(
            "int64", [r.randint(-10**15, 10**16)], "datetime"))
        add("file", 0, "file_writer", True, mx.array("string", ["x 1"]))
        kinds = [k for k, _ in sizes]
        out.sort(key=lambda t: (kinds.index(t["owner_type"]), t["owner"],
                                t["key"].encode()))
        return out

    def model(self):
        r = self.r
        n_axes = r.randint(1, 4)
        for i, name in enumerate(self.names(n_axes, "axis")):
            self.axes.append({
                "name": name,
                "role": "sample" if i == 0 else r.choice(
                    ["feature", "other", "subject"]),
                "ids": self.names(r.choice([0, 1, 3, 6, 12]), "id")})
        m = {"axes": self.axes, "fields": [], "matrices": [], "trees": [],
             "hierarchies": [], "attributes": []}
        for i, x in enumerate(self.axes):
            m["fields"] += self.fields("axis", i, len(x["ids"]))
            if r.random() < 0.5:
                fields, self.keys[i] = self.keyed(i)
                m["fields"] += fields
        m["matrices"] = [self.matrix(x)
                         for x in self.names(r.randrange(4), "matrix")]
        for kind, size in ("matrix_rows", "n_rows"), ("matrix_cols", "n_cols"):
            for i, x in enumerate(m["matrices"]):
                if r.random() < 0.5:
                    m["fields"] += self.fields(kind, i, x[size])
        if r.random() < 0.5:
            m["fields"] += self.fields("history", 0, r.randrange(4))
        m["trees"] = [self.tree(x) for x in self.names(r.randrange(3), "tree")]
        for name in self.names(r.randrange(3), "hierarchy"):
            ax = r.randrange(n_axes)
            mine = [(i, f["values"]) for i, f in enumerate(m["fields"])
                    if f["owner_type"] == "axis" and f["owner"] == ax]
            good = [i for i, a in mine if (
                a["type"] == "string" and "" not in a["data"]) or (
                a["logical"] == "enum" and "" not in a["levels"])]
            sure = [i for i, a in mine if a["logical"] == "none"
                    and a["type"] not in ("string", "list", "bool")]
            if good:
                m["hierarchies"].append({"name": name, "axis": ax, "levels": [
                    {"field": i, "confidence": r.choice([None] + sure)}
                    for i in r.sample(good, r.randint(1, len(good)))]})
        m["attributes"] = self.attributes(m)
        return m


class Failure(Exception):
    pass


def run(moxi, *args):
    done = subprocess.run([moxi, *args], capture_output=True)
    if done.returncode:
        raise Failure("moxi %s: status %d: %s" % (
            " ".join(args[:3]), done.returncode,
            done.stderr.decode("utf-8", "replace")))
    return done.stdout.decode("utf-8")


def dump(moxi, path):
    lines = run(moxi, "dump", path).split("\n")
    return [x for x in lines if not x.startswith('  "sha256": ')]


def without_file(lines):
    model = json.loads("\n".join(lines))
    model["attributes"] = [
        t for t in model["attributes"] if t["owner_type"] != "file"
        or not (t["key"].startswith("file_") or t["key"] == "derived_from")]
    return model


def check(moxi, path, tmp):
    def at(name):
        return os.path.join(tmp, name)
    old = dump(moxi, path)
    run(moxi, "info", path)
    run(moxi, "export", path, "--all", at("one"))
    run(moxi, "create", "--from", at("one"), "--reencode", "-o", at("a.moxi"))
    new = dump(moxi, at("a.moxi"))
    if new != old:
        where = next((i for i, (x, y) in enumerate(zip(old, new)) if x != y),
                     min(len(old), len(new)))
        raise Failure("the dumps differ at line %d:\n  %.300s\n  %.300s" % (
            where + 1, "".join(old[where:where + 1]),
            "".join(new[where:where + 1])))
    run(moxi, "create", "--from", at("one"), "--compression", "none",
        "--file-written", "2026-01-02T03:04:05Z", "-o", at("b.moxi"))
    if without_file(dump(moxi, at("b.moxi"))) != without_file(old):
        raise Failure("the dumps differ without --reencode")
    mx.read(at("b.moxi"))     # the other implementation takes it as well
    run(moxi, "export", at("a.moxi"), "--all", at("two"))
    names = sorted(os.listdir(at("one")))
    if names != sorted(os.listdir(at("two"))):
        raise Failure("the second folder has other files")
    for name in names:
        if name != "manifest.tsv" and not filecmp.cmp(
                os.path.join(at("one"), name), os.path.join(at("two"), name),
                False):
            raise Failure("%s differs in the second folder" % name)
    return names


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("moxi")
    p.add_argument("files", nargs="*")
    p.add_argument("--count", type=int, default=300)
    p.add_argument("--seed", type=int, default=1)
    a = p.parse_args()
    moxi = os.path.abspath(a.moxi)
    failed = n_newick = n_nodes = 0
    jobs = a.files or range(a.seed, a.seed + a.count)
    for job in jobs:
        with tempfile.TemporaryDirectory() as tmp:
            path = job
            if not a.files:
                path = os.path.join(tmp, "random.moxi")
                mx.write(Maker(job).model(), path, codec="none")
            try:
                names = check(moxi, path, tmp)
            except Failure as e:
                failed += 1
                print("FAIL %s: %s" % (job, e))
                continue
            n_newick += sum(x.endswith(".nwk") for x in names)
            n_nodes += sum(x.startswith("tree") and x.endswith(".tsv")
                           for x in names)
    print("round trip: %d files, %d failed (%d trees as Newick text, %d as "
          "tables)" % (len(jobs), failed, n_newick, n_nodes))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
