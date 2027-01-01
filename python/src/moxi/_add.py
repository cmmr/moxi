"""One call that adds to an existing file.

The arrays that the file has are carried over as they are (moxi_add_file() of the C
library), and only what is new is encoded. A field that the file has changes in one case: text,
or an enum, can become a reference (moxi_link_field()). And set_default() is the one function that
changes an attribute of the file.
"""

from __future__ import annotations

import datetime
import functools
import json
import math
import numbers
import os
from typing import Any

import numpy as np

from . import _core
from ._attributes import is_hash
from ._columns import add_strings, to_column
from ._core import UsageError
from ._dataset import Dataset
from ._keys import linked, target
from ._read import read_outline
from ._version import __version__
from ._write import _Writing, _open_writer, _program, _to_microseconds

_DETAILS = ("citations", "inputs", "environment", "duration")

_ABOUT = """{first}

    This is ``Dataset.{method}()`` for a file, and takes the same arguments after the name of
    the file. It returns the new hash of the file.

    What the file has already is carried over as it is, without being read into Python. The older file is
    replaced when the new one is complete and has been checked, and stays as it is when
    anything fails. Others who write the same file wait. The new file names the older one
    in the attribute ``derived_from``, and a row of its history says what was added. The
    entries and fields that the file has stay as they are, but for a column of text or an enum
    that becomes a reference: with ``add_ref()``, or the column of the subjects (see
    ``Dataset.set_keys()``) when the axis of the subjects is added.

    That row has the time, this package and its version, the method and the name of what was
    added. ``step`` says more, as a dict with any of these:

    citations:    what to cite for the step, a list of DOIs or full references.
    inputs:       the hashes of other moxi files that went into it, a list, as in
                  ``moxi.info(path).sha256``. That of the older file is always there, before
                  these.
    environment:  the platform and the versions of packages, a str, preferably JSON.
    duration:     how long it took, in seconds.

    What is left out, or None, is a missing value. An empty list says that there are no
    citations, which is something else than not to know.
    """


def _step_details(step: Any) -> tuple:
    """The four columns of the history that a caller can fill, None where nothing is known."""
    step = {} if step is None else step
    if not isinstance(step, dict) or not set(step) <= set(_DETAILS):
        raise UsageError("`step` must be a dict with any of the keys " + ", ".join(_DETAILS))
    citations, inputs, environment, duration = (step.get(k) for k in _DETAILS)
    lists = []
    for key, v in (("citations", citations), ("inputs", inputs)):
        v = [v] if isinstance(v, str) else v if v is None else list(v)
        if v is not None and not all(isinstance(s, str) for s in v):
            raise UsageError(f"`step`: `{key}` must be a list of str")
        lists.append(v)
    if not all(map(is_hash, lists[1] or [])):
        raise UsageError("`step`: every element of `inputs` must be the sha256 of a file")
    if environment is not None and not isinstance(environment, str):
        raise UsageError("`step`: `environment` must be a str")
    if duration is not None:
        if isinstance(duration, (bool, np.bool_)) or not isinstance(duration, (numbers.Real, np.number)) or not math.isfinite(duration):
            raise UsageError("`step`: `duration` must be a number of seconds")
        duration = float(duration)
    return (*lists, environment, duration)


def _is_text(v: Any) -> bool:
    c = to_column(v, "a field")
    return c.logical == "enum" or (c.type == "string" and c.logical == "none")


def _adder(method: str, first: str, default: Any):
    wrapped = getattr(Dataset, method)

    def add(path: Any, *args: Any, step: Any = None, **options: Any) -> str:
        details = _step_details(step)
        path = os.fsdecode(path)
        if not os.path.exists(path):
            raise FileNotFoundError(2, os.strerror(2), path)
        writer = _open_writer(path, 9, True, 2 ** 22, "wait")
        try:
            # read when nobody else can write it any more
            ds, field_numbers = read_outline(path)
            old = {k: len(getattr(ds, k)) for k in ("axes", "matrices", "trees", "hierarchies")}
            before = {n: (a.ids, dict(a.fields), dict(a.attributes), {f: target(a, f) for f in a.fields}) for n, a in ds.axes.items()}
            ds._in_file = set(ds.axes)  # for link_keys()
            made = wrapped(ds, *args, **options)
            ds = linked(ds)
            links = {}
            for n, (ids, fields, attributes, targets) in before.items():
                a = ds.axes[n]
                links.update({(n, f): target(a, f) for f, v in fields.items()
                              if f in a.fields and targets[f] is None and target(a, f) is not None and _is_text(v)})
                if a.ids is not ids or a.attributes != attributes or list(a.fields) != list(fields) or any(
                        a.fields[f] is not v and (n, f) not in links for f, v in fields.items()):
                    raise UsageError(f"this changes the axis '{n}', which the file has; read the file, add to the dataset, and write it")
            parameters = {}
            new_default = method == "set_default"
            if new_default:
                parameters["default"] = ds.attributes["default"]
            elif default is not None:
                parameters["name"] = args[0] if args and default == "" else options.get("name", getattr(made, "name", default))
            if links:
                parameters["linked"] = {f"{n}.{f}": to for (n, f), to in links.items()}
            now = _to_microseconds(datetime.datetime.now(datetime.timezone.utc), "the time")
            # what the file has, and the new axes, go through a dataset in memory
            memory = _core.open_dataset(path)
            try:
                memory.add_file(path, now, "moxi-python", __version__, method, json.dumps(parameters, ensure_ascii=False), *details)
                for n in list(ds.axes)[old["axes"]:]:
                    memory.add_axis(n, bool(ds.axes[n].feature), add_strings(memory, list(ds.axes[n].ids), f"axis '{n}'"))
                for (n, f), to in links.items():
                    memory.link_field(field_numbers[n][f], list(ds.axes).index(to))
                writer.add_dataset(memory, new_default)
            finally:
                memory.close()
            writing = _Writing(writer, ds, old, field_numbers)
            writing.run()
            if new_default:
                writing.attributes("file", 0, {"default": ds.attributes["default"]}, "file")
            return writer.finish(now, _program())
        finally:
            writer.close()

    functools.update_wrapper(add, wrapped)
    add.__module__ = "moxi"
    add.__qualname__ = method
    add.__doc__ = _ABOUT.format(first=first, method=method)
    del add.__wrapped__  # its signature begins with a Dataset
    return add


add_axis = _adder("add_axis", "Adds an axis to a file: features, subjects or any other table.", "")
add_matrix = _adder("add_matrix", "Adds a matrix to a file.", "")
add_tree = _adder("add_tree", "Adds a tree to a file.", "phylogeny")
add_hierarchy = _adder("add_hierarchy", "Adds a hierarchy to a file.", "taxonomy")
add_ref = _adder("add_ref", "Turns a column of text, or an enum, that a file has into a reference to an axis.", None)
set_default = _adder("set_default", "Says which matrix of a file is meant when none is named.", None)
