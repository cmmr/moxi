"""Several threads and programs at one file."""

import subprocess
import sys
import threading
import time

import numpy as np
import pytest

import moxi
from helper import FIXED


def small(value):
    ds = moxi.Dataset(samples=["a", "b"])
    ds.add_axis("asv", ["x", "y", "z"], feature=True)
    ds.add_matrix("counts", np.full((2, 3), value), "asv")
    return ds


def value_of(path):
    values = moxi.read(path).matrix().values
    assert (values == values[0, 0]).all()
    return int(values[0, 0])


def test_one_writer_at_a_time(tmp_path):
    path = tmp_path / "x.moxi"
    moxi.write(small(1), path)
    other = moxi._core.open_writer(str(path), 9, False, 2 ** 22, True)
    with pytest.raises(BlockingIOError, match="another writer"):
        moxi.write(small(2), path, lock="fail")
    assert value_of(path) == 1  # reading does not wait
    moxi.write(small(3), path, lock=None)
    assert value_of(path) == 3
    done = []
    waits = threading.Thread(target=lambda: done.append(moxi.write(small(4), path)))
    waits.start()
    time.sleep(0.3)
    assert not done
    other.close()
    waits.join(60)
    assert done and value_of(path) == 4
    with pytest.raises(moxi.UsageError, match="lock"):
        moxi.write(small(1), path, lock="maybe")
    assert [p.name for p in tmp_path.iterdir()] == ["x.moxi"]


def test_programs(tmp_path):
    """Four programs write in turns while this one reads."""
    path = tmp_path / "x.moxi"
    moxi.write(small(0), path)
    code = ("import sys, numpy as np, moxi\n"
            "for i in range(10):\n"
            "    ds = moxi.Dataset(samples=['a', 'b'])\n"
            "    ds.add_axis('asv', ['x', 'y', 'z'], feature=True)\n"
            "    ds.add_matrix('counts', np.full((2, 3), int(sys.argv[2])), 'asv')\n"
            "    moxi.write(ds, sys.argv[1])\n")
    programs = [subprocess.Popen([sys.executable, "-c", code, str(path), str(k + 1)]) for k in range(4)]
    seen = set()
    while any(p.poll() is None for p in programs):
        seen.add(value_of(path))
        time.sleep(0.01)
    assert [p.returncode for p in programs] == [0] * 4
    assert seen <= set(range(5)) and value_of(path) in range(1, 5)
    assert [p.name for p in tmp_path.iterdir()] == ["x.moxi"]


def test_threads_read_together(tmp_path):
    path = tmp_path / "x.moxi"
    ds = moxi.Dataset(samples=["s%d" % i for i in range(300)])
    ds.add_axis("asv", ["f%d" % i for i in range(200)], feature=True)
    values = np.arange(60000).reshape(300, 200) % 977
    ds.add_matrix("counts", values, "asv")
    moxi.write(ds, path, file_written=FIXED)
    same = []

    def read():
        for _ in range(5):
            same.append(np.array_equal(moxi.read(path).matrix().values, values))

    threads = [threading.Thread(target=read) for _ in range(6)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert same == [True] * 30
