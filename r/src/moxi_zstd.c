/* Zstandard (Meta Platforms, BSD-3-Clause) as one source file: see
 * inst/COPYRIGHTS and, in the repository, c/vendor/zstd/README.md. */

#ifdef MOXI_SYSTEM_ZSTD
typedef int moxi_uses_the_zstd_of_the_system;
#else
#include "zstd/zstd.c"
#endif
