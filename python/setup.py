"""Builds the extension module. Everything else is in pyproject.toml."""

import sys
import sysconfig

from setuptools import Extension, setup
from setuptools.command.build_ext import build_ext

# From Python 3.11 on, one binary serves all later versions: the limited API
# has the buffer protocol since then. Free-threaded builds do not have it.
limited = sys.version_info >= (3, 11) and not sysconfig.get_config_var("Py_GIL_DISABLED")

macros = [
    # core.c opens the files itself, which handles any file name on Windows.
    ("MOXI_NO_STDIO", "1"),
    # zstd marks its functions as visible; these undo that, so that this
    # module exports its init function only and cannot clash with another zstd.
    ("ZSTDLIB_VISIBLE", ""),
    ("ZSTDERRORLIB_VISIBLE", ""),
]
if limited:
    macros.append(("Py_LIMITED_API", "0x030B0000"))


class BuildExt(build_ext):
    def build_extensions(self):
        if self.compiler.compiler_type != "msvc":
            for ext in self.extensions:
                ext.extra_compile_args += ["-O2", "-fvisibility=hidden"]
        super().build_extensions()


setup(
    ext_modules=[
        Extension(
            "moxi._core",
            sources=["c/core.c", "c/moxi.c", "c/zstd/zstd.c"],
            depends=["c/moxi.h", "c/zstd/zstd.h", "c/zstd/zstd_errors.h"],
            include_dirs=["c", "c/zstd"],
            define_macros=macros,
            py_limited_api=limited,
        )
    ],
    cmdclass={"build_ext": BuildExt},
    options={"bdist_wheel": {"py_limited_api": "cp311"}} if limited else {},
)
