"""The test files that come with the specification (section 19)."""

import json

import pytest

import moxi
from content import compare
from helper import HAS_PANDAS, TESTDATA, round_trip

MANIFEST = TESTDATA / "manifest.tsv"
FILES = [line.split("\t") for line in MANIFEST.read_text("utf-8").splitlines()[1:]] if MANIFEST.exists() else []

pytestmark = pytest.mark.skipif(not FILES, reason="no test files")


@pytest.mark.parametrize("name, result, section, shows", FILES, ids=[f[0] for f in FILES])
def test_file(name, result, section, shows, tmp_path):
    path = TESTDATA / name
    if result != "valid":
        for f in (moxi.validate, moxi.read):
            with pytest.raises(moxi.MoxiError) as e:
                f(path)
            assert e.type is (moxi.UnsupportedError if result == "unsupported" else moxi.InvalidError), str(e.value)
        # what a matrix or a tree is made of is checked also when the file is not
        if section in ("10.1", "10.2", "10.3", "11.2") and name != "invalid/map_repeated.moxi":
            for sparse in (False, True):
                with pytest.raises(moxi.InvalidError):
                    moxi.read(path, verify=False, sparse=sparse)
        return
    moxi.validate(path)
    moxi.info(path)
    compare(path, json.loads(path.with_suffix(".json").read_text("utf-8")))
    if name == "valid/unknown_keys.moxi":   # a reader takes them and a writer does not
        return
    x = moxi.read(path, pandas=False, sparse=True)
    new = round_trip(x, tmp_path, allow_unregistered=True)
    assert round_trip(new, tmp_path, allow_unregistered=True).sha256 == new.sha256
    if HAS_PANDAS:
        moxi.read(path, pandas=True)


def test_all_files_are_listed():
    found = {p.relative_to(TESTDATA).as_posix() for part in ("valid", "invalid") for p in (TESTDATA / part).glob("*.moxi")}
    assert found == {f[0] for f in FILES}
