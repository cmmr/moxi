"""Tests `moxi export --format sql`: loads the scripts into databases.

    python c/cli/tests/check_sql.py MOXI [--count N] [--seed N] [--postgres ARGS]

Takes the study of the README, the files in testdata/valid and testdata/moxi, the
folder data/everything, and N files with random content and awkward names from
check_roundtrip.py. It writes each of them as SQL with all matrices, once long and
once wide, and runs the script in

  - SQLite, as it comes with Python, with its check of foreign keys;
  - DuckDB, when the package duckdb is installed;
  - PostgreSQL, when --postgres has the arguments of psql that lead to an empty
    database, such as --postgres="-h /tmp -p 5433 -U me". Its schema `public` is
    emptied for each file.

What the tables hold is compared with what the independent implementation in
tools/pyref reads in the file: the rows of every table, and the values of every
column and matrix. SQLite may have a number that differs in the last digit of a
double, since not every version of it reads decimals exactly.
"""

import argparse
import datetime
import math
import os
import shlex
import shutil
import sqlite3
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path.insert(0, os.path.join(ROOT, "tools", "pyref"))
sys.path.insert(0, HERE)
import moxiref as mx  # noqa: E402
from check_roundtrip import Maker  # noqa: E402

try:
    import duckdb
except ImportError:
    duckdb = None

SIDES = {"matrix_rows": "attached_rows", "matrix_cols": "attached_cols"}
EPOCH = datetime.datetime(1970, 1, 1)


class Failure(Exception):
    pass


def quoted(name):
    return '"%s"' % name.replace('"', '""')


# ---- what the file holds ------------------------------------------------------

def usual(a):
    """Are all dates in the years 1 to 9999, so that the column has a type of dates?"""
    day = 1 if a["logical"] == "date" else 86400 * 10**6
    return all(x is None or -719162 * day <= x < 2932897 * day for x in a["data"])


def values_of(model, a):
    """The values of an array as a database gives them, and NULL as None."""
    if a["logical"] == "enum":
        return [None if x is None else a["levels"][x] for x in a["data"]]
    if a["logical"] == "ref":
        ids = model["axes"][a["axis"]]["ids"]
        return [None if x is None else ids[x] for x in a["data"]]
    if a["logical"] in ("date", "datetime"):
        if not usual(a):
            return [None if x is None else ... for x in a["data"]]
        unit = "days" if a["logical"] == "date" else "microseconds"
        return [None if x is None else EPOCH + datetime.timedelta(**{unit: x})
                for x in a["data"]]
    if a["type"] == "list":
        return [None if x is None else ... for x in a["data"]]
    return as_single(a["data"]) if a["type"] == "float32" else a["data"]


class Single(float):
    """A float32, which is written with the digits that it needs, such as 0.1."""


def as_single(values):
    return [x if x is None else Single(x) for x in values]


def expected(model, wide):
    """{(kind, object): {column: values}}; the column None holds the identifiers. Pairs
    have the key (kind, object, field)."""
    out = {}
    fields = model["fields"]
    owners = [("axis", i, "axis", x["name"], x["ids"])
              for i, x in enumerate(model["axes"])]
    for side, n, ax in (("matrix_rows", "row_map", "row_axis"),
                        ("matrix_cols", "col_map", "col_axis")):
        for i, x in enumerate(model["matrices"]):
            owners.append((side, i, SIDES[side], x["name"], side_ids(model, x, n, ax)))
    steps = [f for f in fields if f["owner_type"] == "history"]
    if steps:
        n = len(steps[0]["values"]["data"])
        owners.append(("history", 0, "history", None, list(range(1, n + 1))))
    for owner_type, no, kind, name, ids in owners:
        own = [f for f in fields if f["owner_type"] == owner_type and f["owner"] == no]
        if not own and owner_type != "axis":
            continue
        table = out[kind, name] = {None: ids}
        for f in own:
            a = f["values"]
            if a["type"] == "list" and a["child"]["logical"] == "ref":
                child, at, pairs = values_of(model, a["child"]), 0, []
                for entry, n in zip(ids, a["data"]):
                    pairs += [(entry, x) for x in child[at:at + (n or 0)]]
                    at += n or 0
                out[kind, name, f["name"]] = pairs
                continue
            table[f["name"]] = values_of(model, a)
            if f["reason"]:
                table[f["name"], "why"] = values_of(model, f["reason"])
    for x in model["matrices"]:
        rows = side_ids(model, x, "row_map", "row_axis")
        cols = side_ids(model, x, "col_map", "col_axis")
        cells = {(rows[r], cols[c]): v for (r, c), v in stored_cells(x).items()}
        if x["col_axis"] == 0 and x["row_axis"] != 0:      # samples come in rows
            rows, cols = cols, rows
            cells = {(c, r): v for (r, c), v in cells.items()}
        if wide:
            rest = None if x["implicit_missing"] else 0
            out["matrix", x["name"]] = (rows, cols, {
                (r, c): cells.get((r, c), rest) for r in rows for c in cols})
        else:
            out["matrix", x["name"]] = (rows, cols, cells)
    for t in model["trees"]:
        ids = model["axes"][t["axis"]]["ids"]
        none = 2**32 - 1
        n = len(t["parent"]["data"])
        has = t["length"]["data"] if t["length"] else [None] * n
        nodes = {v: (None if p == none else p, ids[v] if v < len(ids) else None)
                 for v, p in enumerate(t["parent"]["data"])
                 if v >= len(ids) or p != none or has[v] is not None}
        out["tree", t["name"]] = (nodes, t)
    return out


def stored_cells(x):
    """{(row, column): value}: all cells of a dense matrix, and those that a sparse one
    lists, on both sides of the diagonal when it is symmetric."""
    full, r, out = mx.matrix_cells(x), 0, {}
    for chunk in x["chunks"]:
        for k in range(chunk["row_count"]):
            at = range(x["n_cols"])
            if x["layout"] == "sparse":
                at = chunk["indices"][chunk["offsets"][k]:chunk["offsets"][k + 1]]
            for c in at:
                if x["elem_type"] == "float32":
                    full[r][c], = as_single([full[r][c]])
                out[r, c] = full[r][c]
                if x["symmetric"]:
                    out[c, r] = full[r][c]
            r += 1
    return out


def side_ids(model, x, which, axis):
    ids = model["axes"][x[axis]]["ids"]
    return ids if x[which] is None else [ids[i] for i in x[which]["data"]]


# ---- what a database holds -------------------------------------------------------

inexact = False         # may the database miss a double by the last bit or two?


def same(got, want):
    if want is ...:
        return got is not None
    if got is None or want is None:
        return got is want
    if isinstance(want, float):
        if want != want or want - want != 0:               # NaN, Inf: SQLite has text
            words = {"NaN": math.nan, "Infinity": math.inf, "-Infinity": -math.inf}
            got = words.get(got, got)
            return got == want or (got != got and want != want)
        if isinstance(want, Single):
            return struct.unpack("<f", struct.pack("<f", got))[0] == want
        # (some versions of SQLite, such as 3.46, read 0.025896746 as the double next to it)
        return float(got) == want or (inexact and math.isclose(
            got, want, rel_tol=1e-15, abs_tol=8 * math.ulp(0.0)))
    if isinstance(want, datetime.datetime):
        if isinstance(got, datetime.date) and not isinstance(got, datetime.datetime):
            got = datetime.datetime(got.year, got.month, got.day)
        if isinstance(got, str):
            got = datetime.datetime.fromisoformat(got)
        return got == want
    if isinstance(want, int) and abs(want) >= 2**63:       # SQLite rounds
        return int(got) == want or float(got) == float(want)
    return got == want


def compare(query, model, wide):
    """query runs a statement and returns its rows."""
    notes, seen = {}, set()
    names = [r[0] for r in query("tables")]
    attrs = "moxi_attributes" if not any(
        x.lower() == "moxi_attributes" for x in objects(model)) else None
    if attrs is None:
        attrs = next(x for x in names if x.startswith("moxi_attributes_") and
                     x[16:].isdigit())
    rows = query('SELECT * FROM %s' % quoted(attrs)) if attrs in names else []
    for kind, obj, field, key, _, value in rows:
        if key in ("moxi:sql_name", "moxi:sql_reasons"):
            notes[kind, obj, field, key] = value
    n = sum(1 for r in rows if not r[3].startswith("moxi:"))
    if n != len(model["attributes"]):
        raise Failure("%d attributes, and not %d" % (n, len(model["attributes"])))
    levels = [(r[1], r[2]) for r in rows if r[3] == "moxi:level"]
    want = [(h["name"], model["fields"][x["field"]]["name"])
            for h in model["hierarchies"] for x in h["levels"]]
    if levels != want:
        raise Failure("the hierarchies are %r, and not %r" % (levels, want))

    def table_of(kind, obj):
        default = obj if kind in ("axis", "matrix", "tree") else \
            "moxi_history" if kind == "history" else "%s_%s" % (obj, kind)
        if kind == "history" and default not in names:
            pass
        name = notes.get((kind, obj, None, "moxi:sql_name"), default)
        if kind == "history":
            own = [x for x in names if x.startswith("moxi_history")
                   and x not in objects(model)]
            name = min(own, key=len)
        if name not in names:
            raise Failure("there is no table %r" % name)
        seen.add(name)
        return name

    def check(what, got, want):
        if len(got) != len(want):
            raise Failure("%s: %d values, and not %d" % (what, len(got), len(want)))
        for i, (x, y) in enumerate(zip(got, want)):
            if not same(x, y):
                raise Failure("%s: value %d is %r, and not %r" % (what, i, x, y))

    for key, want in expected(model, wide).items():
        kind, obj = key[:2]
        if len(key) == 3:
            name = notes.get((*key, "moxi:sql_name"),
                             "%s_%s" % (table_of(kind, obj), key[2]))
            seen.add(name)
            got = query("SELECT * FROM %s" % quoted(name))
            if sorted(map(repr, got)) != sorted(map(repr, want)):
                raise Failure("%s: other pairs" % name)
            continue
        name = table_of(kind, obj)
        got = query("SELECT * FROM %s" % quoted(name))
        head = query("columns", name)
        if kind == "tree":
            nodes, t = want
            if {r[0]: (r[1], r[2]) for r in got} != nodes:
                raise Failure("%s: other nodes" % name)
            inner = len(model["axes"][t["axis"]]["ids"])
            for k, part, first in (("length", "length", 0), ("label", "label", inner),
                                   ("support", "support", inner)):
                if not t[part]:
                    continue
                at = head.index(k)
                for r in got:
                    x = t[part]["data"][r[0] - first] if r[0] >= first else None
                    if not same(r[at], x):
                        raise Failure("%s: %s of %d" % (name, k, r[0]))
        elif kind == "matrix":
            rows, cols, cells = want
            if wide:
                if head[1:] != cols:
                    raise Failure("%s: the columns %r" % (name, head))
                check(name, [r[0] for r in got], rows)
                found = {(r[0], c): x for r in got for c, x in zip(cols, r[1:])}
            else:
                found = {(r[0], r[1]): r[2] for r in got}
                if len(found) != len(got):
                    raise Failure("%s: a cell twice" % name)
            if found.keys() != cells.keys():
                raise Failure("%s: other cells" % name)
            for c, x in cells.items():
                if not same(found[c], x):
                    raise Failure("%s: %r is %r, and not %r" % (name, c, found[c], x))
        else:
            check(name, [r[0] for r in got], want.pop(None))
            at = {x: i for i, x in enumerate(head)}
            if len(head) != len(want) + 1:
                raise Failure("%s: the columns %r" % (name, head))
            for column, x in want.items():
                field, why = column if isinstance(column, tuple) else (column, None)
                if why:
                    sql = notes.get((kind, obj, field, "moxi:sql_reasons"))
                    if sql is None:
                        sql = field + " (reason)"
                        while sql not in at:             # a field is called so
                            sql = field + " (reason)_%d" % (
                                1 if sql.endswith(")") else int(sql.split("_")[-1]) + 1)
                else:
                    sql = notes.get((kind, obj, field, "moxi:sql_name"), field)
                check("%s.%s" % (name, sql), [r[at[sql]] for r in got], x)
    left = set(names) - seen - {attrs}
    if left:
        raise Failure("tables that nobody asked for: %r" % left)


def objects(model):
    return [x["name"] for k in ("axes", "matrices", "trees") for x in model[k]]


# ---- databases ---------------------------------------------------------------------

def in_sqlite(script, model, wide):
    global inexact
    inexact = True
    con = sqlite3.connect(":memory:")
    con.execute("PRAGMA foreign_keys = ON")
    con.executescript(script)

    def query(sql, *of):
        if sql == "tables":
            return con.execute("SELECT name FROM sqlite_master WHERE type = 'table'"
                               ).fetchall()
        if sql == "columns":
            return [d[0] for d in con.execute("SELECT * FROM " + quoted(of[0])
                                              ).description]
        return con.execute(sql).fetchall()
    compare(query, model, wide)
    bad = con.execute("PRAGMA foreign_key_check").fetchall()
    if bad:
        raise Failure("foreign keys without an entry: %r" % bad[:3])
    con.close()


def in_duckdb(script, model, wide):
    global inexact
    inexact = False
    con = duckdb.connect()
    con.execute(script)

    def query(sql, *of):
        if sql == "tables":
            return con.execute("SELECT table_name FROM information_schema.tables"
                               ).fetchall()
        if sql == "columns":
            return [d[0] for d in con.execute("SELECT * FROM " + quoted(of[0])
                                              ).description]
        return con.execute(sql).fetchall()
    compare(query, model, wide)
    con.close()


def in_postgres(path, args, model, wide):
    """The script must run, and every table have the same number of rows as in SQLite."""
    psql = ["psql", *shlex.split(args), "-X", "-q", "-A", "-t", "-v", "ON_ERROR_STOP=1"]

    def run(*more):
        done = subprocess.run([*psql, *more], capture_output=True, encoding="utf-8",
                              env={**os.environ, "PGCLIENTENCODING": "UTF8"})
        notices = [x for x in done.stderr.splitlines() if "truncated" in x]
        if done.returncode or notices:
            raise Failure(done.stderr.strip()[:400])
        return done.stdout
    run("-c", "SET client_min_messages = warning; DROP SCHEMA public CASCADE; "
              "CREATE SCHEMA public")
    run("-f", path)
    with open(path, encoding="utf-8", newline="") as f:
        con = sqlite3.connect(":memory:")
        con.executescript(f.read())
    names = [r[0] for r in con.execute(
        "SELECT name FROM sqlite_master WHERE type = 'table'")]
    count = " UNION ALL ".join("SELECT %d, count(*) FROM %s" % (i, quoted(x))
                               for i, x in enumerate(names))
    want = ["%d|%d" % r for r in con.execute(count)]
    with tempfile.NamedTemporaryFile("w", suffix=".sql", encoding="utf-8",
                                     newline="", delete=False) as f:
        f.write(count)
    got = sorted(run("-f", f.name).split())
    os.unlink(f.name)
    if got != sorted(want):
        raise Failure("other numbers of rows: %r, %r" % (got, want))


def run(moxi, *args):
    done = subprocess.run([moxi, *args], capture_output=True)
    if done.returncode:
        raise Failure("moxi %s: status %d: %s" % (
            " ".join(args[:3]), done.returncode,
            done.stderr.decode("utf-8", "replace")))
    return done.stdout.decode("utf-8")


def odd_names():
    """Names that a database keeps for itself, cuts, or would take for another one; and
    axes that refer to each other in a circle, and to themselves."""
    long = "a name of more than 63 bytes, which PostgreSQL cuts, and then \u00e9\u00e9"
    names = ["samples", "sqlite_x", "samples_pkey", "moxi_attributes", "MOXI_history",
             long + "1", long + "2", "moxi_sqlite_x", "samples_parents"]
    m = {"axes": [{"name": x, "feature": False, "ids": ["a", "b", "xmin"]}
                  for x in names],
         "fields": [], "matrices": [], "trees": [], "hierarchies": [], "attributes": []}
    for i in range(len(names)):
        for name, a in (
                ("next", mx.array("uint32", [1, 0, None], "ref",
                                  axis=(i + 1) % len(names))),
                ("self", mx.array("uint32", [2, 2, 0], "ref", axis=i)),
                ("parents", mx.array("list", [2, None, 0], child=mx.array(
                    "uint32", [0, 2], "ref", axis=0))),
                ("xmin", mx.array("bool", [True, None, False])),
                ("id", mx.array("float64", [0.5, math.inf, math.nan])),
                (long + "1", mx.array("string", ["1", None, "it's"])),
                (long + "2", mx.array("string", ["2", "", "NULL"]))):
            m["fields"].append({"name": name, "owner_type": "axis", "owner": i,
                                "values": a, "reason": mx.array(
                                    "uint8", [None, None, 0], "enum", levels=["why"])
                                if a["data"][2] is None else None})
    m["matrices"].append(mx.make_matrix(
        "xmin", 0, 1, [[1, 0, 0], [0, 0, 5], [0, 0, None]], "uint8"))
    m["attributes"] = [
        {"key": "file_writer", "owner_type": "file", "owner": 0, "scalar": True,
         "value": mx.array("string", ["x"])},
        {"key": "file_written", "owner_type": "file", "owner": 0, "scalar": True,
         "value": mx.array("int64", [0], "datetime")}]
    return m


def files(moxi, tmp, count, seed):
    """(label, path) of everything that is tested."""
    example = os.path.join(tmp, "example")
    shutil.copytree(os.path.join(ROOT, "docs", "example"), example)
    out = os.path.join(example, "study.moxi")
    env = {**os.environ, "PATH": os.path.dirname(moxi) + os.pathsep +
           os.environ["PATH"]}
    # The shell is looked up on the PATH here: on Windows, a bare "bash" would be the one
    # of the system folder, which is not the shell that the tests run in.
    shell = shutil.which("sh") or shutil.which("bash") or "sh"
    r = subprocess.run([shell, "build.sh"], cwd=example, env=env,
                       capture_output=True)
    if r.returncode != 0:
        sys.exit("build.sh failed:\n" + r.stderr.decode("utf-8", "replace"))
    yield "the study of the README", out
    out = os.path.join(tmp, "everything.moxi")
    run(moxi, "create", out, "--from", os.path.join(HERE, "data", "everything"))
    yield "everything", out
    out = os.path.join(tmp, "odd.moxi")
    mx.write(odd_names(), out, codec="none")
    yield "odd names", out
    for folder in "valid", "moxi":
        folder = os.path.join(ROOT, "testdata", folder)
        for name in sorted(os.listdir(folder)):
            if name.endswith(".moxi"):
                yield name, os.path.join(folder, name)
    for i in range(seed, seed + count):
        out = os.path.join(tmp, "random.moxi")
        mx.write(Maker(i).model(), out, codec="none")
        yield "random %d" % i, out


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("moxi")
    p.add_argument("--count", type=int, default=60)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--postgres")
    a = p.parse_args()
    moxi = os.path.abspath(a.moxi)
    kinds = [("SQLite " + sqlite3.sqlite_version, in_sqlite)]
    if duckdb:
        kinds.append(("DuckDB " + duckdb.__version__, in_duckdb))
    n = {"--long": 0, "--wide": 0}
    failed = no_wide = 0
    with tempfile.TemporaryDirectory() as tmp:
        for label, path in files(moxi, tmp, a.count, a.seed):
            model = mx.read(path)
            for shape in n:
                script = os.path.join(tmp, "x.sql")
                try:
                    try:
                        run(moxi, "export", path, "--all", shape, "--format", "sql",
                            "--to", script, "--force")
                    except Failure as e:
                        if shape == "--wide" and "Use --long" in str(e):
                            no_wide += 1
                            continue
                        raise
                    n[shape] += 1
                    with open(script, encoding="utf-8", newline="") as f:
                        text = f.read()
                    for name, test in kinds:
                        try:
                            test(text, model, shape == "--wide")
                        except (Failure, sqlite3.Error) as e:
                            raise Failure("%s: %s" % (name, e)) from e
                        except Exception as e:
                            if type(e).__module__ not in ("duckdb", "_duckdb"):
                                raise
                            raise Failure("%s: %s" % (name, e)) from e
                    if a.postgres is not None:
                        in_postgres(script, a.postgres, model, shape == "--wide")
                except Failure as e:
                    failed += 1
                    print("FAIL %s %s: %s" % (label, shape, e))
    print("SQL: %d scripts with long matrices and %d with wide ones, %d failed; %d files "
          "have a matrix that cannot be wide; in %s%s" % (
              n["--long"], n["--wide"], failed, no_wide,
              " and ".join(k for k, _ in kinds),
              " and PostgreSQL" if a.postgres is not None else ""))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
