"""Compares the package with the independent implementation in tools/pyref,
which is run as a program. Needs the repository, Python 3.10, and zstd: the
package zstandard or Python 3.14."""

import importlib.util
import json
import subprocess
import sys

import pytest

import moxi
from content import compare, dense
from helper import FIXED, HAS_PANDAS, ROOT, STUDIES, full_dataset

REFERENCE = ROOT / "tools" / "pyref" / "moxiref.py"
EXAMPLES = sorted((ROOT / "build" / "crosscheck").glob("*.moxi"))  # left there by tools/crosscheck.sh

pytestmark = pytest.mark.skipif(
    not REFERENCE.exists() or sys.version_info < (3, 10)
    or not (sys.version_info >= (3, 14) or importlib.util.find_spec("zstandard")),
    reason="the reference implementation cannot run here")


def reference(command, path, *options):
    done = subprocess.run([sys.executable, "-I", str(REFERENCE), command, *options, str(path)], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE)
    assert done.returncode == 0, done.stderr.decode("utf-8", "replace")
    return done.stdout


def without_storage(d):
    """The dump without the hash and what the writer chooses: the width of
    numbers, and the layout of matrices."""
    def widths(x):
        if isinstance(x, dict):
            for key in ("type", "elem_type"):
                if key in x and x[key].rstrip("0123456789") in ("int", "uint", "float"):
                    x[key] = "float" if x[key].startswith("float") else "integer"
            for v in x.values():
                widths(v)
        elif isinstance(x, list):
            for v in x:
                widths(v)

    d = json.loads(json.dumps(d))
    widths(d)
    d.pop("sha256")
    for m in d["matrices"]:
        m["cells"] = dense(m)
        del m["chunks"], m["layout"]
    return d


def test_registered_keys():
    """The table in the library is the one that the reference has from the
    specification."""
    spec = importlib.util.spec_from_file_location("moxiref", REFERENCE)
    moxiref = importlib.util.module_from_spec(spec)
    sys.modules["moxiref"] = moxiref
    spec.loader.exec_module(moxiref)
    from moxi import _core
    from moxi._types import OWNER_CODES

    words = {"string*": "strings", "date or datetime": "time"}
    every = {key for keys in moxiref.REGISTERED.values() for key in keys} | {"nonsense", ""}
    for owner, keys in moxiref.REGISTERED.items():
        for key in every:
            want = keys.get(key)
            assert _core.key_type(OWNER_CODES[owner], key) == words.get(want, want), (owner, key)
    for name in every | set(moxiref.HISTORY_TYPES):
        want = moxiref.HISTORY_TYPES.get(name)
        assert _core.key_type(OWNER_CODES["history"], name) == words.get(want, want), name


@pytest.mark.parametrize("options", [{}, {"level": None}, {"chunk_entries": 7}], ids=str)
def test_full_dataset(tmp_path, options):
    path = tmp_path / "full.moxi"
    moxi.write(full_dataset(), path, file_written=FIXED, **options)
    reference("check", path, "--canonical")
    compare(path, json.loads(reference("dump", path)))


@pytest.mark.parametrize("path", STUDIES + EXAMPLES, ids=lambda p: p.stem)
@pytest.mark.parametrize("pandas", [False, pytest.param(True, marks=pytest.mark.skipif(not HAS_PANDAS, reason="no pandas"))])
def test_files(path, tmp_path, pandas):
    before = json.loads(reference("dump", path))
    if not pandas:
        compare(path, before)
    x = moxi.read(path, pandas=pandas)
    new = tmp_path / "new.moxi"
    moxi.write(x, new, file_written=x.attributes["file_written"], file_writer=x.attributes["file_writer"])
    reference("check", new, "--canonical")
    after = json.loads(reference("dump", new))
    assert without_storage(after) == without_storage(before)
