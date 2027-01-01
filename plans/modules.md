# One library, not parts

Decided by the owner, 2027-01-01: the C library stays one file that everyone copies, also who only
reads. moxi is small beside zstd, which everyone who copies it needs anyway (about 180 KB compiled
against 583 KB, or 132 KB for zstd's decoder alone). One thing for all is less to explain and less to
keep in step. Who wants less can cut it out.

So `moxi.c` is not divided into a reader, a writer and a file for editing, and no switch
`MOXI_NO_EDIT` comes. What a measurement of 2027-01-01 found, and what is worth keeping from it:

- Dividing would have saved the projects that we know (mieco, the R and Python packages, the program)
  nothing: all of them use the writer and the editing.
- The switches that exist (`MOXI_NO_WRITER`, `MOXI_NO_STDIO`, `MOXI_NO_ZSTD`, `MOXI_NO_LOCK`) stay. CI
  builds only the first. All 16 combinations compiled with `-Werror` that day; a job that builds them
  would keep it so.
- `moxi_open()`, the form that takes a source of the caller, has no caller in the program, the
  packages or the tests.

New features go into the one library when R, Python or mieco need them (Newick, see
[export.md](export.md)), and into the program when only the program does (SQL).
