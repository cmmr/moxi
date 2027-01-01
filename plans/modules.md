# Dividing the C library into parts that can be left out

Proposed 2027-01-01. Nothing is implemented. This plan replaces section 2 of [sql.md](sql.md).

## 1. The goal and the rule

A project that copies moxi's library should be able to leave out what it does not need, and see from
the list of files what it has.

There are to be two kinds of optional file:

- An **add-on** needs only `moxi.h`. It has a `.c` and a `.h` file of its own, and nothing in
  `moxi.c` knows of it. Who wants it copies it and compiles it. `moxi_biom.c` is one.
- A **part** needs the inside of `moxi.c`. It is a `.c` file that `moxi.c` includes, unless a switch
  such as `MOXI_NO_WRITER` is defined. Who does not want it sets the switch and does not copy the file.

Something becomes an add-on or a part only when all of this holds:

1. Somebody would leave it out: a project that we know, or a kind of project that is easy to name.
2. Without it, the library still reads every valid file, refuses every invalid one, and writes valid
   files. The rules of the specification are not optional.
3. What it saves is worth one more file to copy and one more build to test.

## 2. What is in the library today

Version 0.8.0, commit `ac6a0a2`. Bytes are machine code and constants with gcc 13.3, `-O2`, x86-64. A
small function that the compiler puts into its caller counts for the caller, so the bytes of a row are
approximate. Savings in the later sections come from real builds with and without the code.

`c/moxi.c`:

| Part | Lines | Bytes |
|---|--:|--:|
| Errors, memory, threads, byte order, text, types, filters | 588 | 2,000 |
| CRC-32 | 32 | 450 |
| SHA-256 | 94 | 1,500 |
| Registered names, and the check of their types | 149 | 2,000 |
| The rules of the directory | 729 | 13,100 |
| Contents of arrays, and numbers of any type | 381 | 9,000 |
| Reader: open, blocks, directory, records, lookups | 837 | 14,000 |
| Reader: arrays | 128 | 1,900 |
| Reader: matrices, dense | 282 | 7,200 |
| Reader: matrices, sparse | 295 | 8,300 |
| Validation, the check of a tree, the default matrix | 303 | 6,300 |
| *Reader, together* | *3,818* | *66,000* |
| Writer: state, blocks, start and end | 333 | 4,200 |
| Writer: files by path, with 45 lines for the lock | 438 | 6,400 |
| Writer: arrays and numbers | 511 | 10,100 |
| Writer: objects and matrices | 555 | 14,200 |
| Writer: identity, order, directory, finish | 453 | 9,200 |
| Datasets in memory | 83 | 1,200 |
| *Writer, together* | *2,373* | *45,300* |
| Editing: `moxi_add_dataset` | 838 | 23,900 |
| Editing: `moxi_add_step` | 247 | 5,900 |
| Editing: `moxi_link_field`, `moxi_set_feature_axis` | 136 | 2,900 |
| Editing: `moxi_add_file` | 69 | 2,100 |
| *Editing, together* | *1,290* | *34,800* |
| **All** | **7,481** | **146,000** |

The object file is 180 KB, with the text of messages and the tables for unwinding.

Beside it:

| File | Lines | Bytes |
|---|--:|--:|
| `moxi.h` | 1,037 | |
| `moxi_biom.c` and `.h` | 2,047 | 46,300 |
| `zstd.c` (both directions) | 47,979 | 583,000 |
| `zstddeclib.c` (the decoder alone) | 22,760 | 132,000 |
| The program, `c/cli/*.c` | 8,745 | 220,000 |
| of it `newick.c` | 949 | 18,400 |
| of it `table.c` and `values.c` | 1,080 | 21,400 |
| of it `folder.c` and `export.c` | 950 | 23,800 |
| of it `dump.c` | 368 | 10,100 |

**zstd is three times the size of everything else that a writer copies.** A reader that takes the
decoder alone saves 451 KB. No division of `moxi.c` comes near that.

### Who uses what

| | Program | R | Python | mieco |
|---|---|---|---|---|
| Writer, datasets in memory | yes | yes | yes | yes |
| `moxi_add_dataset` | yes | yes | yes | yes |
| its choice of entries (rows, columns and tips that move) | once: `export --biom --rows` | no | no | no |
| `moxi_add_step` | through `moxi_add_file` | through `moxi_add_file` | through `moxi_add_file` | yes |
| `moxi_link_field`, `moxi_add_file` | yes | yes | yes | no |
| `moxi_validate` | yes | yes | yes | yes |
| BIOM | yes | no | no | yes |

- None of the four leaves out the writer or the editing. mieco took the reader alone until moxi 0.5.0.
- No program or package calls these public functions: `moxi_open`, `moxi_retain`,
  `moxi_writer_set_codec`, `moxi_begin_matrix`, `moxi_add_chunk`, `moxi_derive_from` and, until the
  command line's revision, `moxi_set_feature_axis`. All are small, and the library uses some itself.
  `moxi_open`, for a source of the caller's own, has no test either. It should get one.
- **A finer division would gain little.** When the linker drops every function that a consumer cannot
  reach, the compiled library loses 4% for R, 4% for Python, 5% for mieco and 3% for the program.

## 3. The division

| File | Kind | Lines | Bytes saved without it | Who leaves it out |
|---|---|--:|--:|---|
| `moxi.c`, `moxi.h` | the core: the reader | 3,820 and 1,037 | | nobody |
| `moxi_write.c` | part, `MOXI_NO_WRITER` | 2,380 | 93,400, with `moxi_edit.c` | a project that only reads |
| `moxi_edit.c` | part, `MOXI_NO_EDIT` (new) | 1,295 | 40,700 | a project that only writes new files |
| `moxi_biom.c`, `.h` | add-on (exists) | 2,047 | 46,300 | R, Python |
| `moxi_sql.c`, `.h` | add-on (planned) | not written | | R, Python, mieco |
| `moxi_newick.c`, `.h` | add-on (a decision, section 9) | about 700 | about 14,000 | R, mieco |

### `moxi_write.c`

- **Holds** everything from "Writer" to the end of "Datasets in memory", with
  `moxi_writer_finish_dataset`.
- **Needs** 55 private functions and tables of the reader: numbers, filters, hashes, the rules of the
  directory, validation. This is why it cannot be an add-on.
- **Changes** in `moxi.c`: none but the move. The switch exists and is tested.
- **Saves** source: 3,660 of 7,481 lines for a reader, and 36 KB of 77 KB compressed. The compiled
  size of a reader stays at 87 KB, because the switch does that today.

### `moxi_edit.c`

- **Holds** `moxi_add_dataset`, `moxi_add_step`, `moxi_link_field`, `moxi_set_feature_axis` and
  `moxi_add_file`. `moxi_write.c` includes it at its end.
- **Needs** 46 private functions, 1 private table, and the insides of 7 structures, among them
  `moxi_file` and `moxi_writer` (26 members of it). It copies compressed blocks as they are, shares
  arrays between datasets and reads back what a writer already has. `moxi.h` offers none of that.
- **Nothing else in the library calls it**, so the cut is clean. `moxi.c` compiles without it and
  without a warning.
- **Changes** in `moxi.h`: the 140 lines that declare it go between `#ifndef MOXI_NO_EDIT` and
  `#endif`.
- **Saves** 40.7 KB of 180 KB compiled, and 13 KB of compressed source. None of the four consumers gains
  that. It is for others: an instrument or a pipeline that writes a file once.

### `moxi_sql.c`

It can be an add-on, as `sql.md` says, when two points of that plan change:

- **The module writes the tables, the program writes how to load them.** Only the program knows the
  names of the files in the folder and the line `#moxi:types` in them. So the module writes
  `CREATE TABLE` and the keys, and `export` adds the statements that load the files.
- **Matrices need a long form.** The folder has a matrix as it is stored, with a column for each
  column. The schema wants a table of row, column and value, and databases limit the number of columns.
  So `export --sql` has to write matrices in long form as well. That code stays in the program.

### `moxi_newick.c`

- The reader in `newick.c` was ported from mieco's `read_tree.c`. Python has a Newick writer of its own
  (75 lines) and no reader, which its README lists as missing. R takes trees from the package ape.
- About 690 of the 949 lines are Newick. The rest is the table of nodes, which stays in the program.
- It is not a mere move. The code ends the program at an error, in 7 places, and uses the program's
  buffers and number texts. As an add-on it has to return a status and a message, as `moxi_biom.c`
  does.
- It saves nobody anything. It would give Python a reader of trees, with the same rules as the program.
  mieco would keep its own: it turns underscores into blanks, and it works without a moxi file.

## 4. What stays, and why

| Part | Size | Why it stays |
|---|---|---|
| The choice of entries in `moxi_add_dataset` | 306 lines, 12.6 KB compiled, 3 KB compressed | R, Python and mieco would all drop it, so this is the only split that would make their copies smaller. But it is 1.7% of what moxi and zstd take together, and it is woven into the rest of the function. Not worth a switch now |
| Steps of the history | 247 lines | `moxi_add_file` needs it, and mieco calls it |
| Validation | 251 lines, 5.6 KB | All four call it, and the writer's option `validate` needs it. A switch would save 3% |
| Registered names and their types | 149 lines, 2 KB | A file that breaks them is invalid (D13.1, D14). A library without them would accept such files and write them |
| Datasets in memory | 83 lines of their own | 70 lines all over `moxi.c` ask whether something is a dataset or a file |
| Sparse, dense, symmetric, chunks | 577 lines in the reader | A reader MUST accept all of them (D17.3) |
| Trees | no part of their own | Their rules are among those of the directory and in validation |
| SHA-256, CRC-32 | 126 lines, 2 KB | Every file has both hashes, and a writer MUST write them |
| The lock | 45 lines, 0.6 KB | It has its switch, for systems without `flock`, and not for size |
| `table.c`, `values.c`, `folder.c`, `export.c` | 2,030 lines in the program | R and Python do not repeat them. They take data frames, and their users read text with R's or pandas' own functions. The code also has 87 places that end the program |
| `dump.c` | 368 lines in the program | Only the program and the tool `moxi_dump` use it, and it needs `moxi.h` alone. It can become an add-on on the day somebody asks |

R, Python and the program each have code that finds the axis of a table and suggests links. It works on
the objects of each language, before there is a file. A shared C function would need all of them to
convert their data first. It stays three times.

`moxi_r_read.c` of the R package already is an add-on: it needs `moxi.h` and R, and mieco copies it.

## 5. The mechanism

**Parts are text that `moxi.c` includes.** At the end of `moxi.c`:

```c
#define MX_PART
#ifndef MOXI_NO_WRITER
#include "moxi_write.c"   /* not copied? then define MOXI_NO_WRITER */
#endif
```

A part begins with `#ifdef MX_PART` and is empty without it. So nothing goes wrong when a build compiles
every `.c` file of a folder, as R does.

- One object file, as today. Whoever compiles `moxi.c` compiles the same thing as before.
- All private functions stay `static`. No new names are visible to the linker.
- A file that is missing stops the build, with its name. A feature cannot get lost in silence.

A trial of this division passes all tests of the library and the program, those of the R package, and
those of the Python package but for one that needs the folder `testdata`. The object file has the same
size to the byte.

Rejected:

| | Why not |
|---|---|
| **Everything as an add-on on `moxi.h`** | Right for BIOM and SQL. Editing would need new public functions that only it uses: to copy an array with its blocks, to read and replace the arrays of a writer, to set its message, and others. A public function is a promise for ever |
| **Switches only, one file** | Works for the compiled size, and is what we have. A reader still copies 3,660 lines that it does not want, and nobody sees from the files what a copy has |
| **A private header, with each part compiled by itself** | Tried for editing: a header of about 330 lines, and 46 functions named `mx_...` that are visible to the linker. Programs with two copies of moxi in them, such as R with moxi and mieco, must hide them; mieco needs a special header for that today. Each build would list more files |
| **Many small sources and a generated `moxi.c`** | SQLite does this. It pays for a hundred files, not for 7,500 lines. There would be a generated file to keep in step, and the optional parts would still need switches |
| **One header with everything (stb)** | `moxi.c` needs feature macros before the first system header, and takes two seconds to compile. That does not fit a header |

What others do points the same way. SQLite has its extensions as separate files on the public interface,
and its documentation warns that the `SQLITE_OMIT_...` switches may not work with the single file. zstd
divides by direction: a decoder can be built alone. So: few switches, each of them tested, and the line
between reading and writing first.

## 6. What each consumer copies afterwards

| | `moxi.c`, `.h` | `_write.c` | `_edit.c` | `_biom` | `_sql` | `_newick` | zstd | Saved against today |
|---|---|---|---|---|---|---|---|---|
| Reads only | yes | no | no | no | no | no | decoder | 3,660 lines, 155 KB of source; compiled size as with the switch today |
| Writes new files only | yes | yes | no | no | no | no | both | 1,290 lines, 40.7 KB compiled |
| mieco | yes | yes | yes | yes | no | no | both | nothing |
| R package | yes | yes | yes | no | no | no | both | nothing |
| Python package | yes | yes | yes | no | no | decision | both | nothing |
| The program | yes | yes | yes | yes | yes | yes | both | nothing |

**The division does not make any of our own copies smaller.** What it gives them is that new features,
SQL first, do not make them larger. What it gives others is a choice.

## 7. What CI has to cover

Today CI tests the full build, the one with reversed bytes, the one with the zstd of the system, and the
reader alone. It never builds with `MOXI_NO_STDIO`, `MOXI_NO_ZSTD` or `MOXI_NO_LOCK`.

Add one job, `switches`, on Linux with gcc:

1. Compile `moxi.c` with every combination that makes sense, with `-Werror`: with and without
   `MOXI_NO_STDIO` and `MOXI_NO_ZSTD`, times reader alone, full, `MOXI_NO_LOCK`, `MOXI_NO_EDIT` and both.
   That is 20 builds of about 2 seconds.
2. Run `test_moxi` with each of `MOXI_NO_STDIO`, `MOXI_NO_ZSTD`, `MOXI_NO_LOCK` and `MOXI_NO_EDIT`
   alone, and `test_processes` and `test_biom` with `MOXI_NO_EDIT`.
3. In the job of the reader alone, copy `moxi.c`, `moxi.h` and the decoder to an empty folder and build
   there. Then the list of files in the README is tested too. Run it on `testdata/valid` and
   `testdata/invalid` as well: a part must not change which files are accepted.

All of this passes on the trial. `test_datasets` and `test_threads` need the editing, and
`test_processes` needs the lock. The other platforms, the sanitizers and the fuzzers go on with the full
build.

An add-on needs no configurations. It has a test of its own, as `test_biom` is.

**Conformance.** No switch may change the rules that a file has to follow. One does limit a reader, and
that stays as it is: `MOXI_NO_ZSTD` reports compressed files as unsupported, and a reader MUST accept
both codecs (D17.3). The README should say that such a build is not a full reader.

## 8. The order of work

Each stage leaves all tests passing. It starts when the command line's revision is merged, so that no
two people move the same lines.

1. **The safety net.** The job `switches` for the switches of today, and a test of `moxi_open`. No change
   of the library.
2. **The cut.** Move the lines into `moxi_write.c` and `moxi_edit.c`, in one commit that changes nothing
   else. Add `MOXI_NO_EDIT` to `moxi.h` and to the job. In the same commit: the prerequisites in
   `c/Makefile`, the lists in `tools/sync-r.sh` and `tools/sync-python.sh`, `depends` in
   `python/setup.py`, and "To use the library elsewhere" in `c/README.md`, with the first two rows of the
   table in section 6.
3. **mieco.** `data-raw/sync_moxi.r` gets the two files. Its list `upstream` goes, because the writer is
   no longer a range of lines in `moxi.c`; `.covrignore` names the two files, as it names `moxi_biom.c`.
   mieco's next sync stops with a message until this is done.
4. **`moxi_sql.c`**, by `sql.md` with the changes of section 3.
5. **`moxi_newick.c`**, if it is wanted: first inside the program, whose tests of trees stay as they are,
   and then in Python.

## 9. Risks

- **Four files in place of two.** "Copy `moxi.c` and `moxi.h`" was easy to say. Who forgets a file gets
  an error that names it.
- **A `.c` file that is included** surprises some people and some editors. The first line of each part
  says so.
- **Blame.** `git blame` needs `-C` to look behind the move.
- **Too many switches.** Each one doubles the builds. The rule of section 1 is there to refuse the next.

## 10. Decisions for the owner

1. **Divide `moxi.c` into the reader, `moxi_write.c` and `moxi_edit.c`?** Recommended: yes. It costs
   little, nothing in the code changes, and it does what was asked for projects that copy moxi. It saves
   our own projects nothing.
2. **The new switch `MOXI_NO_EDIT`, although nobody asks for it yet?** Recommended: yes, together with the
   file. The cut is clean, and it costs a few builds in one job. If not, `moxi_edit.c` should stay within
   `moxi_write.c`.
3. **Take the choice of entries out of R, Python and mieco?** Recommended: no. It is 1.7% of the whole.
4. **`moxi_newick.c`?** Recommended: only if the Python package is to read Newick, and then as the last
   stage. It is a new feature for Python, and no saving.
5. **`export --sql` also writes matrices in long form, and the program rather than the module writes the
   statements that load the files?** Recommended: yes. The plan for SQL does not work otherwise.
