/*
 * main.c - the `moxi` command-line program: commands, help, validate, dump.
 *
 * SPDX-License-Identifier: MIT
 */
#include "cli.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <wchar.h>
#if defined(_MSC_VER)
#pragma comment(lib, "shell32") /* CommandLineToArgvW; gcc links it anyway */
#endif
#endif

static const char HELP[] =
    "usage: moxi COMMAND [arguments]\n"
    "\n"
    "Work with moxi files, which hold multi-omics datasets.\n"
    "\n"
    "  create     make a moxi file from tables, trees and BIOM files\n"
    "  add        add more of these to a moxi file\n"
    "  export     write a part of a file, or all of it, as text\n"
    "  info       summarize a file\n"
    "  validate   check files completely\n"
    "  dump       print everything in a file as JSON\n"
    "\n"
    "  moxi help COMMAND     more about a command\n"
    "  moxi help actions     all options of the actions of `create` and `add`\n"
    "  moxi help types       the types of columns and attributes\n"
    "  moxi help keys        the attributes and the columns of the history that the\n"
    "                        format defines\n"
    "  moxi --version        version of this program\n";

static const char HELP_CREATE[] =
    "usage: moxi create FILE ACTION...     make FILE, which must not exist yet\n"
    "\n"
    "  moxi create study.moxi --features counts.tsv\n"
    "\n"
    "  moxi create study.moxi \\\n"
    "      --features counts.tsv --name 16s --cols asvs \\\n"
    "      --metadata samples.tsv \\\n"
    "      --metadata taxonomy.tsv \\\n"
    "      --hierarchy Domain Phylum Family Genus \\\n"
    "      --tree phylogeny.nwk\n"
    "\n"
    "  moxi create study.moxi --from table.biom.json --metadata samples.tsv\n";

static const char HELP_ADD[] =
    "usage: moxi add FILE ACTION...        add to FILE, which must exist\n"
    "\n"
    "  moxi add study.moxi --features proteins.tsv --name proteomics --cols proteins\n"
    "\n"
    "  moxi add study.moxi --metadata subjects.tsv\n"
    "\n"
    "  moxi add study.moxi \\\n"
    "      --results pcoa.tsv --cols pcs \\\n"
    "      --results treatment_effect.tsv\n"
    "\n"
    "  moxi add study.moxi --attr unit umol/L --on metabolite_means\n";

static const char HELP_SHORT[] =
    "\n"
    "An action says what a file is for. It begins with its flag, and its options follow. Every\n"
    "value is an argument of its own, so put quotes around one that has blanks. A value cannot\n"
    "begin with `--`; use R, Python or --from with a folder for such a name. The actions are\n"
    "carried out from left to right. The file is written at the end, and an error leaves\n"
    "everything as it was. Nothing is printed but errors and warnings. --verbose says what moxi\n"
    "has found out from the files and what it has done by itself.\n"
    "\n"
    "Actions, with the options that are needed most; `moxi help actions` has all of them\n"
    "  --features FILE [--name NAME] [--rows AXIS] [--cols AXIS]\n"
    "                                 a table of measurements\n"
    "  --metadata FILE [--on NAME] [--name NAME]\n"
    "                                 a table about samples, features, subjects, runs or\n"
    "                                 anything else\n"
    "  --tree FILE [--on AXIS]        a tree that is data, such as a phylogeny\n"
    "  --results FILE [--name NAME] [--cols AXIS]\n"
    "                                 what was computed: an ordination, distances, a table of\n"
    "                                 tests, or a tree\n"
    "  --hierarchy LEVEL... [--on AXIS]\n"
    "                                 fields that are the ranks of a taxonomy, or another\n"
    "                                 classification, from broad to narrow\n"
    "  --link FIELD --to AXIS         a field of text becomes a ref to another axis\n"
    "  --attr KEY VALUE... [--on NAME]\n"
    "                                 an attribute of the file, or of something in it. `--tag\n"
    "                                 KEY` after another action gives one to all that it adds\n"
    "  --from PATH                    a BIOM table (JSON or classic text), or a folder that\n"
    "                                 `moxi export` wrote\n"
    "\n"
    "Axes\n"
    "  A matrix has an axis of rows and an axis of columns. `samples` is the axis of the\n"
    "  samples, and `sample` means the same.\n"
    "\n"
    "  moxi compares the identifiers of a table with the axes that are there. Rows or columns\n"
    "  that are all on an axis are that axis, also when they are only some of it. When none of\n"
    "  them is on an axis, they make a new one. An axis gets its entries from the action that\n"
    "  makes it, and no more later.\n"
    "\n"
    "Names\n"
    "  Matrices and trees are called after their files, and so is the axis that a table of\n"
    "  --metadata or --results makes. The new axis of a matrix is called MATRIX_rows or\n"
    "  MATRIX_cols. Options give better names. A hierarchy is hierarchy1, hierarchy2 and so on.\n"
    "  No two axes, matrices, trees and hierarchies can have the same name, and letter case\n"
    "  does not tell two names apart. A field can be called as it likes, but when its axis has\n"
    "  that field already, it gets _1, _2 and so on after its name, with a warning.\n"
    "\n"
    "Refs\n"
    "  A column of text whose values are all identifiers of one axis becomes a ref to it: with\n"
    "  subjects.tsv in the file, `samples.subject` points to the axis `subjects`. This happens\n"
    "  at the end of the command, so the order of the actions does not matter. A field of text\n"
    "  that the file has already becomes a ref to an axis that the command makes. --no-refs\n"
    "  turns this off for an action, and --ref COLUMN AXIS says it outright.\n";

static const char HELP_CREATE_ONLY[] =
    "\n"
    "The samples\n"
    "  The first action must supply the samples: --features, --metadata or --from. In the first\n"
    "  table of --features, the rows are the samples unless `--cols samples` is given. When your\n"
    "  tables have different samples, begin with a table that lists all of them.\n";

static const char HELP_TARGETS[] =
    "\n"
    "What an attribute is for\n"
    "  --on 16s                       the axis, matrix, tree or hierarchy of this name, or when\n"
    "                                 there is none, the only field of this name\n"
    "  --on samples age               the field `age` of `samples`, an axis or a matrix\n"
    "  Without them, it is for the file. `--attr default NAME` sets the matrix that is used\n"
    "  when a program names none. Without it, that is the first matrix of the file.\n";

static const char HELP_ACTIONS[] =
    "The actions of `moxi create` and `moxi add`, with all their options\n"
    "\n"
    "A value cannot begin with `--`. Use R, Python or --from with a folder for such a name.\n"
    "\n"
    "--features FILE          a table of measurements, which becomes a matrix. An axis that it\n"
    "                         makes is one of features. One that is there becomes one when the\n"
    "                         table has no other features, and stays one\n"
    "    --name NAME              the name of the matrix; that of the file when left out\n"
    "    --rows AXIS              what the rows are, and the columns. Without these options,\n"
    "    --cols AXIS              moxi looks at the identifiers, and calls a new axis\n"
    "                             MATRIX_rows or MATRIX_cols\n"
    "    --store WORD...          how to store it: integer, bool, float32, float64, int8 to\n"
    "                             uint64; dense or sparse; symmetric or full. A sparse matrix\n"
    "                             leaves out its zeros (implicit-zero) or its missing cells\n"
    "                             (implicit-missing). moxi chooses what is left open. A\n"
    "                             matrix in which a number has a decimal point is stored as\n"
    "                             float64, also when all are whole; `integer` changes that\n"
    "    --keep-nan               NaN is a value and not missing\n"
    "--metadata FILE          a table about the entries of an axis. The first column has their\n"
    "                         identifiers, and the others become fields. When all of them are\n"
    "                         on an axis, the table is about that one. When none is, it makes a\n"
    "                         new axis, which is not one of features\n"
    "    --on AXIS                the axis\n"
    "    --on MATRIX              fields for the rows or the columns of one matrix only, in the\n"
    "                             command that adds it. The identifiers say which of the two\n"
    "    --name NAME              make a new axis of this name; that of the file when left out\n"
    "    --prune                  leave out rows about entries that are not there\n"
    "--tree FILE              a tree, in Newick format or as a table of nodes\n"
    "    --on AXIS                the axis of its tips; the only feature axis when left out\n"
    "    --name NAME              that of the file when left out, or tree1 for standard input\n"
    "    --prune                  leave out tips that are not on the axis\n"
    "    --rooted, --unrooted     what the tree is, when it does not say it itself\n"
    "    --node-labels WORD       what the labels of internal nodes are: name, support, or\n"
    "                             auto: numbers are support values when all lie from 0 to 100\n"
    "    --underscores-as-blanks  a tip a_b without quotes also means `a b`\n";

static const char HELP_ACTIONS_2[] =
    "--results FILE           what was computed. moxi sees from the file what it is:\n"
    "                         - a tree in Newick format, over the axis that has its tips\n"
    "                         - a matrix, when the rows and the columns each have an axis, which\n"
    "                           an option names or moxi finds: distances between samples, or an\n"
    "                           ordination with --cols\n"
    "                         - any other table, which becomes an axis of its own with an entry\n"
    "                           for each row. All columns are fields, and the first says what a\n"
    "                           row is about. A table of tests is one\n"
    "                         No axis that it makes is one of features. It never adds fields to\n"
    "                         an axis that is there; --metadata does\n"
    "    --name NAME              the name of the matrix, the axis or the tree; that of the file\n"
    "                             when left out\n"
    "    --rows, --cols, --store, --keep-nan\n"
    "                             for a matrix, as for --features\n"
    "    --on, --prune, --rooted, --unrooted, --node-labels, --underscores-as-blanks\n"
    "                             for a tree, as for --tree; --on is needed only when several\n"
    "                             axes have the tips\n"
    "--hierarchy LEVEL...     fields that are the levels of a classification, broad to narrow\n"
    "    --on AXIS                the only feature axis when left out\n"
    "    --name NAME              hierarchy1, hierarchy2 and so on when left out\n"
    "    --level-confidence LEVEL FIELD\n"
    "                             the field that has the confidence of a level\n"
    "    --clean-names            drop rank prefixes (g__), and make names such as\n"
    "                             `unclassified` missing values\n"
    "--link FIELD             a field of text, or an enum, becomes a ref to another axis\n"
    "    --to AXIS                the axis whose identifiers it has\n"
    "    --on AXIS                the axis that has the field, when several have one\n";

static const char HELP_ACTIONS_3[] =
    "--attr KEY VALUE...      an attribute: one value, or several for a sequence\n"
    "    --on NAME                what it is for: the axis, matrix, tree or hierarchy of this\n"
    "                             name, or when there is none, the only field of this name. The\n"
    "                             file when left out\n"
    "    --on OWNER FIELD         the field of this axis or matrix, when several have one of this\n"
    "                             name, or an object is called so\n"
    "    --on-history FIELD       a column of the table of --history\n"
    "    --as TYPE                its type, such as uint16. When left out, it is the one\n"
    "                             that the format defines for KEY, or else text\n"
    "    --sequence               one value is a sequence, too\n"
    "--from PATH              a BIOM table with its metadata and taxonomy, or a folder\n"
    "    --name, --cols, --store, --keep-nan\n"
    "                             for BIOM, as for --features; --cols names the axis of the\n"
    "                             features\n"
    "    --reencode               for a folder in which nothing was changed: make the same\n"
    "                             file again, with the same attributes about it\n"
    "--history FILE           for `create`: a table of processing steps, oldest first. The\n"
    "                         first column numbers them\n"
    "\n"
    "Fields, for --metadata and for a table of --results\n"
    "    --type COLUMN TYPE       such as date, integer or string; see `moxi help types`\n"
    "    --ref COLUMN AXIS        the column has identifiers of this axis, which can also come\n"
    "                             later in the command\n"
    "    --ref-list COLUMN AXIS   it has several in a cell, as in a;b;c\n"
    "    --enum COLUMN LEVEL...   its values are these levels\n"
    "    --ordered COLUMN LEVEL...\n"
    "                             and the levels are ranked from low to high\n"
    "    --reason COLUMN FIELD    the column says why values of a field are missing\n"
    "    --ranks NAME...          names for the levels of a column of lineages, also for\n"
    "                             --from. Such a column is called `taxonomy`, `Taxon` or\n"
    "                             similar, and is split at semicolons\n"
    "    --prefix TEXT            put before the name of every field, with nothing between, also\n"
    "                             for --from. The options above name a column as the file has it,\n"
    "                             and later actions the field with its prefix\n"
    "\n"
    "For every action but --link, --attr and --history\n"
    "    --tag KEY [VALUE]        an attribute for all that the action adds: the matrix, a new\n"
    "                             axis, the tree, the hierarchy and the fields. Without VALUE,\n"
    "                             it is the boolean true. Repeatable. An --attr for the same\n"
    "                             thing wins\n"
    "\n"
    "Refs\n"
    "    --no-refs                text stays text, and no field of the file becomes a ref to an\n"
    "                             axis that the action makes. Also for --features and --from\n";

static const char HELP_ACTIONS_4[] =
    "    When every value of a column of text from --metadata or --results is an identifier of\n"
    "    one axis, the column becomes a ref to it at the end of the command. The samples go\n"
    "    before other axes. When several others have the values, --ref has to say which one is\n"
    "    meant. An enum stays an enum, and a level of a hierarchy stays text.\n"
    "\n"
    "For every table\n"
    "    --sep CHAR               tab, comma, semicolon or a character. Without it, tab or\n"
    "                             comma by what the header line holds\n"
    "    --no-quotes              quote marks are plain text\n"
    "\n"
    "Empty cells and NA are missing, and so is NaN in a matrix. A file `-` is standard input.\n";

static const char HELP_CREATE_2[] =
    "\n"
    "Options of the command, anywhere after FILE\n"
    "  --verbose                print what was found out from the files, the names that were\n"
    "                           chosen, and each ref\n"
    "  --strict                 every table must name all entries of its axes\n"
    "  --compression none, or zstd [LEVEL]\n"
    "                           zstd 9 when left out; levels are 1 to 22\n"
    "  --chunk-cells N          divide matrices after about N stored cells; 4194304 when left\n"
    "                           out\n"
    "  --file-written TIME      YYYY-MM-DDThh:mm:ssZ; now when left out\n"
    "  --no-wait                fail, and do not wait, when another program is writing FILE\n"
    "  --derived-from FILE      a moxi file that this one is made from. Repeatable\n"
    "  --step-citation, --step-input, --step-environment, --step-duration\n"
    "                           the file gets a history with one step for this command; see\n"
    "                           `moxi help add`. Without them, it has none\n";

static const char HELP_ADD_2[] =
    "\n"
    "Options of the command, anywhere after FILE\n"
    "  --verbose                print what was found out from the files, the names that were\n"
    "                           chosen, and each ref\n"
    "  --strict                 every table must name all entries of its axes\n"
    "  --compression none, or zstd [LEVEL]\n"
    "                           zstd 9 when left out; levels are 1 to 22\n"
    "  --chunk-cells N          divide matrices after about N stored cells; 4194304 when left\n"
    "                           out\n"
    "  --file-written TIME      YYYY-MM-DDThh:mm:ssZ; now when left out\n"
    "  --no-wait                fail, and do not wait, when another program is writing FILE\n"
    "\n"
    "The step for the history\n"
    "  Every command adds one step to the history of the file. It has the time, this program,\n"
    "  the actions and, in `inputs`, the hash of the file as it was before. These options say\n"
    "  more:\n"
    "\n"
    "  --step-citation TEXT     what to cite: a DOI or a full reference. Repeatable\n"
    "  --step-input FILE        another moxi file that the step has read. Repeatable\n"
    "  --step-environment TEXT  platform and versions of packages, preferably as JSON\n"
    "  --step-duration SECONDS  how long it took\n"
    "\n"
    "What the file has stays as it is, but for four things: an axis can get more fields, and\n"
    "become one of features (--features); a field of text can become a ref; and an attribute\n"
    "can get another value (--attr). The older file is replaced when the new one is complete\n"
    "and has been checked. The new one names the older one in `derived_from`.\n";

static const char HELP_EXPORT[] =
    "usage: moxi export FILE [WHAT...] [--to PATH] [options]\n"
    "\n"
    "  moxi export study.moxi --to study                 everything but matrices, as a folder\n"
    "  moxi export study.moxi --all --to study           everything\n"
    "  moxi export study.moxi samples                    one table, on standard output\n"
    "  moxi export study.moxi 16s --to 16s.tsv\n"
    "  moxi export study.moxi --tagged result --to results\n"
    "  moxi export study.moxi --all --format sql --to study.sql\n"
    "  moxi export study.moxi 16s --format biom json --to 16s.biom\n"
    "\n"
    "What to write. When nothing is named, it is everything but the matrices\n"
    "  NAME...                  the axes, matrices, trees and hierarchies of these names, before\n"
    "                           the options. A hierarchy is a table of its axis with its\n"
    "                           levels. MATRIX_attached_rows and MATRIX_attached_cols are the\n"
    "                           fields of the rows and the columns of a matrix\n"
    "  --metadata [AXIS...]     the tables of all axes, or of these\n"
    "  --features               the matrices that have a feature axis\n"
    "  --tagged KEY [VALUE]     all that has this attribute with this value, or with the value\n"
    "                           true when none is given. Of a tagged field, a table of its\n"
    "                           axis with the identifiers and such fields only. Repeatable\n"
    "  --attr                   the attributes of the file and of everything in it\n"
    "  --history                the processing steps\n"
    "  --all                    everything, with the matrices\n"
    "\n"
    "Where to write it\n"
    "  --to PATH                a folder with a table for every object, called after it, and\n"
    "                           `moxi.tsv`, which says what they are. `moxi create FILE --from\n"
    "                           FOLDER` reads it. For one object, PATH can also be a file that\n"
    "                           ends with .tsv, .csv, .txt, .tab, .nwk or .tree. Without --to,\n"
    "                           one object goes to standard output\n"
    "  --force                  write over what is there. Of a folder, the files of an older\n"
    "                           export are removed, and others stay\n"
    "  --verbose                list the files that are written\n"
    "\n";

static const char HELP_EXPORT_2[] =
    "How to write it\n"
    "  --format tsv             tables of text. This is so when --format is left out\n"
    "  --format sql             statements that make a database of it, for SQLite, DuckDB and\n"
    "                           PostgreSQL: `sqlite3 study.db < study.sql`\n"
    "  --format biom [table]    one matrix as a classic BIOM table, with a column for the\n"
    "                           taxonomy of its features. It is the matrix that is named, or\n"
    "                           the default matrix of the file, or its first one\n"
    "  --format biom json       the same as BIOM 1.0, with the metadata of its samples and\n"
    "                           features\n"
    "  --wide [MATRIX...]       a matrix as a table with a column for each entry of one axis.\n"
    "                           This is so for text when neither is given. SQL takes up to\n"
    "                           1,000 columns\n"
    "  --long [MATRIX...]       a matrix as a table of row, column and value, with a line for\n"
    "                           each cell that the file stores. This is so for SQL when\n"
    "                           neither is given\n"
    "                           Without names, both options are for all matrices. With names,\n"
    "                           they are for those, which are written in any case\n"
    "  --rows samples           tables of matrices have the samples in rows. This is so when\n"
    "                           neither is given\n"
    "  --cols samples           they have them in columns\n"
    "  --fields NAME...         of one `--metadata AXIS`, these fields only\n"
    "  --nodes                  trees as tables of nodes, and not in Newick format\n"
    "  --sep CHAR               for one table: tab, comma, semicolon or a character. When left\n"
    "                           out, it is a comma for a file that ends with .csv, and a tab\n"
    "                           otherwise\n"
    "\n"
    "A table has one line with the names of its columns. NA is a missing value, and a ref is\n"
    "the identifier that it points to. Text that would be read back as something else is\n"
    "written in double quotes.\n"
    "\n"
    "In SQL, an axis is a table with its identifiers as the primary key, and a ref is a\n"
    "foreign key. A list of refs is a table of pairs, AXIS_FIELD. A matrix has a foreign key\n"
    "to each axis. A tree is a table of nodes, each with its parent. The history is the table\n"
    "moxi_history, and the attributes and hierarchies are in moxi_attributes.\n";

static const char HELP_TYPES[] =
    "Types of columns and attributes\n"
    "\n"
    "  moxi create study.moxi --metadata samples.tsv --type visit date --type plate string\n"
    "  moxi create study.moxi --metadata samples.tsv --ordered grade low middle high\n"
    "\n"
    "The TYPE of `--type COLUMN TYPE` and of `--attr KEY VALUE --as TYPE` is one of these:\n"
    "\n"
    "  auto                the first of these that fits all values: bool, integer,\n"
    "                      number, date, datetime, string. The same as no type\n"
    "  string              text\n"
    "  bool                true or false\n"
    "  integer             the narrowest integer type that holds the values. Whole\n"
    "                      numbers may be written as 3.0 or 1e3\n"
    "  number              the same when no value has a decimal point or an exponent,\n"
    "                      and float64 otherwise\n"
    "  int8 int16 int32 int64 uint8 uint16 uint32 uint64 float32 float64\n"
    "  date, datetime      YYYY-MM-DD, YYYY-MM-DDThh:mm:ssZ\n"
    "  enum                text with levels (a factor), in order of first appearance\n"
    "\n"
    "Other types have options of their own, in which every name is an argument: --enum,\n"
    "--ordered, --ref, --ref-list and --reason; see `moxi help actions`.\n"
    "\n"
    "With auto, too, a column is an integer only when no value has a decimal point or an\n"
    "exponent. Text is never turned into an enum unless an option says so. It becomes a ref\n"
    "when all values are identifiers of an axis; see `moxi help create`.\n"
    "\n"
    "A table can also say its types itself, in a line that begins with `#moxi:types`. There,\n"
    "and in --type, the other types are written with parentheses:\n"
    "\n"
    "  enum(a;b;c)         text with these levels\n"
    "  ordered(a;b;c)      the same, ranked from low to high\n"
    "  ref(AXIS)           identifiers of entries of an axis\n"
    "  list(TYPE)          a list in every cell, as in a;b;c or [a;b;c]\n"
    "  reason(FIELD)       not a field, but why values of another one are missing. An enum\n"
    "                      may follow: reason(age;enum(not_collected;not_provided))\n"
    "\n"
    "enum16 or ordered32 fix the width of the codes. There are no lists of lists. In lists,\n"
    "and in names and levels in parentheses, a backslash before a semicolon, a bracket or\n"
    "another mark makes it an ordinary character. In a list, NA and an empty item are\n"
    "missing, and \"\" is an empty text. The words of QIIME 2, categorical and numeric, mean\n"
    "string and number.\n";

static const char HELP_INFO[] =
    "usage: moxi info FILE [--verbose | --json]\n"
    "\n"
    "Show what is in a file: its attributes, which begin with `@`; the axes, with their\n"
    "fields, trees and hierarchies; the matrices; and the number of steps in the history,\n"
    "with its columns when some are not those that every step has. The data are not checked;\n"
    "see `moxi validate`.\n"
    "\n"
    "  --verbose    also what moxi finds or writes by itself: the version of the format, the\n"
    "               size, the hash, the compression, `derived_from`, `file_writer` and\n"
    "               `file_written`; which axes are of features; for a matrix, how it is\n"
    "               stored, and the size of its axes when it covers only a part of them; the\n"
    "               number of internal nodes of a tree; and the columns of the history\n"
    "  --json       the same as `moxi dump`\n";

static const char HELP_VALIDATE[] =
    "usage: moxi validate FILE...\n"
    "\n"
    "Check files completely: their structure, every value, and the SHA-256 of the\n"
    "file. The exit status is 0 when all files are valid and 1 otherwise. A message\n"
    "says whether a file is invalid, which means that it breaks a rule of the format,\n"
    "or unsupported, which means that it needs a newer version of this program.\n";

static const char HELP_DUMP[] =
    "usage: moxi dump FILE\n"
    "\n"
    "Validate a file and print everything in it as JSON. Row numbers, codes and\n"
    "references are printed as they are stored.\n";

/* The pages that belong to a command, one after the other. */
static const struct {
    const char *name, *page[5];
} COMMANDS[] = {{"create", {HELP_CREATE, HELP_SHORT, HELP_CREATE_ONLY, HELP_TARGETS, HELP_CREATE_2}},
                {"add", {HELP_ADD, HELP_SHORT, HELP_TARGETS, HELP_ADD_2, NULL}},
                {"actions", {HELP_ACTIONS, HELP_ACTIONS_2, HELP_ACTIONS_3, HELP_ACTIONS_4, NULL}},
                {"export", {HELP_EXPORT, HELP_EXPORT_2, NULL, NULL, NULL}},
                {"info", {HELP_INFO, NULL, NULL, NULL, NULL}},
                {"validate", {HELP_VALIDATE, NULL, NULL, NULL, NULL}},
                {"dump", {HELP_DUMP, NULL, NULL, NULL, NULL}},
                {"types", {HELP_TYPES, NULL, NULL, NULL, NULL}}};

static void print_owner(uint8_t owner)
{
    const moxi_key *k;
    uint32_t i;
    for (i = 0; (k = moxi_key_at(owner, i)) != NULL; i++) printf("  %-19s %-9s %s\n", k->key, k->type, k->meaning);
}

/* The registered keys (spec U2, U3.6), as the library has them. */
static void print_keys(void)
{
    static const char *const owners[6] = {"the file", "an axis", "a field", "a matrix", "a tree", "a hierarchy"};
    uint8_t owner;
    fputs("Attributes that the format defines, and the type that each has\n"
          "\n"
          "  moxi add study.moxi --attr title \"Diet and the gut\"\n"
          "  moxi add study.moxi --attr value_type count --on 16s\n"
          "\n"
          "A file in which one of them has another type is invalid. `strings` is a sequence of\n"
          "text, and `time` a date or a datetime. Any other key is your own, also one that is\n"
          "listed for another kind of thing, and is text unless --as gives a type.\n", stdout);
    for (owner = 0; owner < 6; owner++) {
        printf("\nof %s\n", owners[owner]);
        print_owner(owner);
    }
    fputs("\nColumns of the history (--history) that the format defines. The rule about types is\n"
          "the same. `strings` is a list of text in every row, as list(string); in a table, a\n"
          "semicolon that belongs to the text needs a backslash before it.\n\n", stdout);
    print_owner(MOXI_OWNER_HISTORY);
}

static int print_help(const char *command)
{
    size_t i;
    if (command == NULL) {
        fputs(HELP, stdout);
        return 0;
    }
    for (i = 0; i < sizeof COMMANDS / sizeof COMMANDS[0]; i++)
        if (strcmp(command, COMMANDS[i].name) == 0) {
            size_t k;
            for (k = 0; k < 5 && COMMANDS[i].page[k] != NULL; k++) fputs(COMMANDS[i].page[k], stdout);
            return 0;
        }
    if (strcmp(command, "keys") == 0) {
        print_keys();
        return 0;
    }
    die_usage(NULL, "there is no command '%s'", show(command));
}

/* What a status of the library says about a file (spec D1). */
static const char *verdict(int rc)
{
    const char *what = moxi_status_class(rc);
    return strcmp(what, "invalid") == 0 || strcmp(what, "unsupported") == 0 ? what : "";
}

static int cmd_validate(int argc, char **argv)
{
    cmdline l;
    char err[256];
    int i, bad = 0;
    split_line(&l, "validate", argc, argv);
    if (l.n_flags > 0) die_usage("validate", "unknown option '%s'", show(l.flags[0].name));
    for (i = 0; i < l.n_operands; i++) {
        const char *path = l.operand[i];
        moxi_file *f = NULL;
        int rc = try_open_moxi(path, &f, err, sizeof err);
        if (rc == MOXI_OK && (rc = moxi_validate(f)) != MOXI_OK) snprintf(err, sizeof err, "%s", moxi_errmsg(f));
        if (rc != MOXI_OK) {
            fprintf(stderr, "moxi: %s: %s%s%s\n", path, verdict(rc), *verdict(rc) != '\0' ? ": " : "", err);
            bad = 1;
        } else {
            printf("%s: valid\n", path);
        }
        moxi_close(f);
    }
    if (l.n_operands == 0) die_usage("validate", "no file given");
    close_output(stdout, NULL);
    return bad;
}

static int cmd_dump(int argc, char **argv)
{
    cmdline l;
    const char *file;
    moxi_file *f;
    int bad;
    split_line(&l, "dump", argc, argv);
    if (l.n_flags > 0) die_usage("dump", "unknown option '%s'", show(l.flags[0].name));
    if (l.n_operands == 0) die_usage("dump", "no file given");
    if (l.n_operands > 1) die_usage("dump", "one file at a time, please");
    file = l.operand[0];
    f = open_moxi(file);
    if (moxi_validate(f) != MOXI_OK) die("%s: %s", file, moxi_errmsg(f));
    open_output(NULL);
    bad = cli_dump(f);
    moxi_close(f);
    close_output(stdout, NULL);
    return bad;
}

static int is_help(const char *s) { return strcmp(s, "-h") == 0 || strcmp(s, "--help") == 0; }

static int run(int argc, char **argv)
{
    const char *c;
    int i;
    if (argc < 2) {
        fputs(HELP, stderr);
        return 2;
    }
    c = argv[1];
    if (strcmp(c, "--version") == 0) {
        printf("moxi %s (library %s, file format %d.%d)\n", CLI_VERSION, MOXI_LIBRARY_VERSION, MOXI_FORMAT_MAJOR,
               MOXI_FORMAT_MINOR);
        return 0;
    }
    if (is_help(c) || strcmp(c, "help") == 0) return print_help(argc > 2 ? argv[2] : NULL);
    if (argc > 2 && is_help(argv[2])) return print_help(c);
    for (i = 1; i < argc; i++)
        if (!utf8_ok(argv[i], strlen(argv[i]))) die_usage(NULL, "argument %d is not valid UTF-8", i);
    if (strcmp(c, "create") == 0) return cmd_create(argc - 2, argv + 2);
    if (strcmp(c, "add") == 0) return cmd_add(argc - 2, argv + 2);
    if (strcmp(c, "export") == 0) return cmd_export(argc - 2, argv + 2);
    if (strcmp(c, "info") == 0) return cmd_info(argc - 2, argv + 2);
    if (strcmp(c, "validate") == 0) return cmd_validate(argc - 2, argv + 2);
    if (strcmp(c, "dump") == 0) return cmd_dump(argc - 2, argv + 2);
    die_usage(NULL, "there is no command '%s'", show(c));
}

#if defined(_WIN32)
static UINT old_code_page;
static void restore_code_page(void) { SetConsoleOutputCP(old_code_page); }

static char *to_utf8(const wchar_t *w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = (char *)cli_alloc((size_t)n + 1, 1);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}

/* The arguments of main() are in the local code page. The command line has
 * them in Unicode, but with wildcards where the C library may have put file
 * names; so it is used when the numbers agree, and not for wildcards. */
static char **utf8_arguments(int argc, char **argv)
{
    int n = 0, i;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &n);
    char **out = (char **)cli_alloc((size_t)argc + 1, sizeof *out);
    for (i = 0; i < argc; i++) {
        if (wide != NULL && n == argc && wcspbrk(wide[i], L"*?") == NULL) {
            out[i] = to_utf8(wide[i]);
        } else {
            int len = MultiByteToWideChar(CP_ACP, 0, argv[i], -1, NULL, 0);
            wchar_t *w = (wchar_t *)cli_alloc((size_t)len + 1, sizeof *w);
            MultiByteToWideChar(CP_ACP, 0, argv[i], -1, w, len);
            out[i] = to_utf8(w);
            free(w);
        }
    }
    if (wide != NULL) LocalFree(wide);
    return out;
}
#endif

int main(int argc, char **argv)
{
#if defined(_WIN32)
    argv = utf8_arguments(argc, argv);
    old_code_page = GetConsoleOutputCP();
    if (old_code_page != 0 && old_code_page != CP_UTF8 && SetConsoleOutputCP(CP_UTF8)) atexit(restore_code_page);
#endif
    return run(argc, argv);
}
