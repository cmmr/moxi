"""One call that adds to an existing file.

The arrays that the file has are carried over as they are (moxi_add_file() of the C
library), and only what is new is encoded.
"""

from __future__ import annotations

import datetime
import functools
import json
import os
from typing import Any

from ._core import UsageError
from ._dataset import Dataset
from ._keys import linked
from ._read import read_outline
from ._version import __version__
from ._write import _Writing, _open_writer, _program, _to_microseconds

_ABOUT = """{first}

    This is ``Dataset.{method}()`` for a file, and takes the same arguments after the name of
    the file. It returns the new hash of the file.

    What the file has already is carried over as it is, without being read into Python. The older file is
    replaced when the new one is complete and has been checked, and stays as it is when
    anything fails. Others who write the same file wait. The new file names the older one
    in the attribute ``derived_from``, and a row of its history says what was added. The
    entries and fields that the file has stay as they are.
    """


def _adder(method: str, first: str, default: str):
    wrapped = getattr(Dataset, method)

    def add(path: Any, *args: Any, **options: Any) -> str:
        path = os.fsdecode(path)
        if not os.path.exists(path):
            raise FileNotFoundError(2, os.strerror(2), path)
        writer = _open_writer(path, 9, False, True, 2 ** 22, "wait")
        try:
            # read when nobody else can write it any more
            ds, numbers = read_outline(path)
            old = {k: len(getattr(ds, k)) for k in ("axes", "matrices", "trees", "hierarchies")}
            before = {n: (a.ids, dict(a.fields), dict(a.attributes)) for n, a in ds.axes.items()}
            made = wrapped(ds, *args, **options)
            ds = linked(ds)
            for n, (ids, fields, attributes) in before.items():
                a = ds.axes[n]
                if a.ids is not ids or a.attributes != attributes or list(a.fields) != list(fields) or any(
                        a.fields[f] is not v for f, v in fields.items()):
                    raise UsageError(f"this changes the axis '{n}', which the file has; read the file, add to the dataset, and write it")
            name = args[0] if args and default == "" else options.get("name", getattr(made, "name", default))
            now = _to_microseconds(datetime.datetime.now(datetime.timezone.utc), "the time")
            writer.add_file(path, now, "moxi-python", __version__, method, json.dumps({"name": name}, ensure_ascii=False))
            _Writing(writer, ds, old, numbers).run()
            return writer.finish(now, _program())
        finally:
            writer.close()

    functools.update_wrapper(add, wrapped)
    add.__module__ = "moxi"
    add.__qualname__ = method
    add.__doc__ = _ABOUT.format(first=first, method=method)
    del add.__wrapped__  # its signature begins with a Dataset
    return add


add_axis = _adder("add_axis", "Adds an axis to a file: features, subjects, events or any other table.", "")
add_matrix = _adder("add_matrix", "Adds a matrix to a file.", "")
add_tree = _adder("add_tree", "Adds a tree to a file.", "phylogeny")
add_hierarchy = _adder("add_hierarchy", "Adds a hierarchy to a file.", "taxonomy")
