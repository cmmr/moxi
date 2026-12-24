"""Builds the extension module. Everything else is in pyproject.toml."""

import os
import sys
import sysconfig

from setuptools import Extension, setup
from setuptools.command.build_ext import build_ext

# From Python 3.11 on, one binary serves all later versions: the limited API
# has the buffer protocol since then. Free-threaded builds do not have it.
limited = sys.version_info >= (3, 11) and not sysconfig.get_config_var("Py_GIL_DISABLED")

macros = [
    # zstd marks its functions as visible; these undo that, so that this
    # module exports its init function only and cannot clash with another zstd.
    ("ZSTDLIB_VISIBLE", ""),
    ("ZSTDERRORLIB_VISIBLE", ""),
]
if limited:
    macros.append(("Py_LIMITED_API", "0x030B0000"))

sources = ["c/core.c", "c/moxi.c"]
depends = ["c/moxi.h"]
include_dirs = ["c"]
libraries = []
# MOXI_SYSTEM_ZSTD=1 links the zstd of the system, 1.4.0 or later, instead of
# compiling the copy in c/zstd. CFLAGS and LDFLAGS can say where it is.
if os.environ.get("MOXI_SYSTEM_ZSTD", "0") not in ("", "0"):
    macros.append(("MOXI_SYSTEM_ZSTD", "1"))
    libraries.append("zstd")
else:
    sources.append("c/zstd/zstd.c")
    depends += ["c/zstd/zstd.h", "c/zstd/zstd_errors.h"]
    include_dirs.append("c/zstd")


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
            sources=sources,
            depends=depends,
            include_dirs=include_dirs,
            libraries=libraries,
            define_macros=macros,
            py_limited_api=limited,
        )
    ],
    cmdclass={"build_ext": BuildExt},
    options={"bdist_wheel": {"py_limited_api": "cp311"}} if limited else {},
)
