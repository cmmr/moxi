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
    "  create     build a moxi file from tables, metadata and trees\n"
    "  add        add tables, metadata and trees to a file\n"
    "  export     write a part of a file, or all of it, as text\n"
    "  info       summarize a file\n"
    "  validate   check files completely\n"
    "  dump       print everything in a file as JSON\n"
    "\n"
    "  moxi help COMMAND     more about a command\n"
    "  moxi help types       the types of columns and attributes\n"
    "  moxi help keys        the attributes and the columns of the history that the\n"
    "                        format defines\n"
    "  moxi --version        version of this program\n";

static const char HELP_CREATE[] =
    "usage: moxi create -o OUT.moxi [options] [TABLE]\n"
    "       moxi create -o OUT.moxi --from DIR [--reencode]\n"
    "\n"
    "Tables of numbers\n"
    "  TABLE                          the only matrix; it is called `matrix`, and\n"
    "                                 its feature axis `feature`\n"
    "  -m, --matrix NAME[:AXIS]=FILE  a matrix with a name. AXIS names its feature\n"
    "                                 axis and is NAME when left out; matrices with\n"
    "                                 the same AXIS share their features. Repeatable\n"
    "  -m, --matrix NAME:ROWS,COLUMNS=FILE\n"
    "                                 a matrix over any two axes, for example\n"
    "                                 sample,sample for distances. Its table is read\n"
    "                                 as it is\n"
    "      --samples-in-rows[=NAME,...]\n"
    "                                 samples are the rows of every table, or of\n"
    "                                 those named. The default is features in rows\n"
    "      --store [NAME=]WORD,...    how to store a matrix: a type (integer, bool,\n"
    "                                 int8 to uint64, float32, float64), dense or\n"
    "                                 sparse, symmetric or full. The program chooses\n"
    "                                 what is left out. A sparse matrix does not store\n"
    "                                 its zeros (implicit-zero) or its missing cells\n"
    "                                 (implicit-missing). A matrix in which a number\n"
    "                                 has a decimal point is stored as float64, also\n"
    "                                 when all are whole; `integer` changes that\n"
    "      --default NAME             the matrix to use when none is named\n"
    "      --keep-nan                 NaN in a table is a value and not missing\n"
    "Axes and metadata\n"
    "      --axis NAME[:KIND][=FILE]  declares an axis. KIND is feature (the default):\n"
    "                                 its entries are measured in samples, as taxa and\n"
    "                                 genes are; other: anything else, such as the\n"
    "                                 components of an ordination; or sample, which\n"
    "                                 renames the axis of the samples. The metadata in\n"
    "                                 FILE set the order of the entries. Repeatable\n"
    "  -s, --samples FILE             table of sample metadata. Repeatable\n"
    "  -f, --features [AXIS=]FILE     table of metadata of another axis. Repeatable\n"
    "      --matrix-rows [NAME=]FILE  metadata of the rows of one matrix only, which\n"
    "                                 are its samples unless both axes were named\n"
    "      --matrix-cols [NAME=]FILE  the same for its columns\n"
    "      --history FILE             table of processing steps, oldest first. The\n"
    "                                 first column numbers them. `moxi help keys` lists\n"
    "                                 the columns that the format defines. `create`\n"
    "                                 adds no step of its own\n"
    "      --type [OWNER/]COLUMN=TYPE the type of a column; see `moxi help types`.\n"
    "                                 OWNER is field/AXIS, row-field/MATRIX,\n"
    "                                 col-field/MATRIX or history-field. Repeatable\n"
    "      --taxonomy [AXIS=]COL,...  the columns of the feature metadata that form\n"
    "                                 the taxonomy, from broad to narrow. Rank\n"
    "                                 prefixes and placeholders are dropped\n"
    "      --ranks [AXIS=]NAME,...    names for the levels of a lineage column\n"
    "      --hierarchy [AXIS:]NAME=COL,...\n"
    "                                 any other hierarchy, its columns taken as they\n"
    "                                 are. COL(CONF) names a column with confidences.\n"
    "                                 Repeatable\n";

static const char HELP_CREATE_TABLES[] =
    "Subjects and other tables\n"
    "      --subjects FILE            table of the individuals or sites that samples\n"
    "                                 come from: the axis `subject`. Repeatable\n"
    "      --table NAME=FILE          any other table, for example of medications or\n"
    "                                 drugs, which columns of type ref(NAME) refer to.\n"
    "                                 Its first column has identifiers. Repeatable\n"
    "      --subject-key [AXIS=]COLUMN\n"
    "                                 the column that says whose a row is, in every\n"
    "                                 table that has it, or in that of one axis. It\n"
    "                                 refers to the axis of the subjects: the one that\n"
    "                                 a column of another table refers to, or the one\n"
    "                                 called `subject`. Without either, that axis is\n"
    "                                 made of the identifiers in the column\n"
    "      --time-key [AXIS=]COLUMN   the column that says when: a date, a datetime, a\n"
    "                                 number or an enum\n"
    "      --batch-key [AXIS=]COLUMN  the column that says which processing batch, such\n"
    "                                 as the sequencing run or the extraction plate; its\n"
    "                                 values are text\n"
    "      --subject-key AXIS=, --time-key AXIS=, --batch-key AXIS=\n"
    "                                 the axis has no such key, although it has a column\n"
    "                                 of that name\n"
    "Trees\n"
    "  -t, --tree [AXIS[:NAME]=]FILE  a tree over an axis, in Newick format or as a\n"
    "                                 table of nodes. The name is `phylogeny` when\n"
    "                                 left out. Repeatable\n"
    "      --prune-trees              drop tips that are not on the axis; without\n"
    "                                 this they are an error\n"
    "      --underscores-as-blanks    a tip a_b without quotes also means `a b`\n"
    "      --node-labels auto|name|support\n"
    "                                 what labels of internal nodes are. With auto,\n"
    "                                 numbers are support values when all of them lie\n"
    "                                 from 0 to 100, and other labels are names\n"
    "      --rooted[=TREE,...], --unrooted[=TREE,...]\n"
    "                                 for all trees or for some, given as AXIS or\n"
    "                                 AXIS:NAME. Without this, [&R] or [&U] says it,\n"
    "                                 or else a root with two children or fewer\n";

static const char HELP_CREATE_2[] =
    "Attributes\n"
    "      --title TEXT, --description TEXT, --identifier TEXT, --data-license ID\n"
    "      --data-owner TEXT, --data-citation TEXT, --file-author TEXT  (repeatable)\n"
    "      --attr [OWNER/]KEY=VALUE   any attribute, as in project=X1 or\n"
    "                                 matrix/16s/value_type=count. OWNER is one of\n"
    "                                 axis/AXIS, matrix/MATRIX, field/AXIS/COLUMN,\n"
    "                                 tree/AXIS/TREE, hierarchy/AXIS/HIERARCHY,\n"
    "                                 row-field/MATRIX/COLUMN, col-field/... or\n"
    "                                 history-field/COLUMN; the file without it. A\n"
    "                                 type can follow the key, as in cycles(uint8)=7.\n"
    "                                 KEY[]=VALUE adds to a sequence. In a key, one of\n"
    "                                 = ( [ / needs a backslash before it\n"
    "      --attributes FILE          table with the columns owner, key, type, value\n"
    "      --derived-from FILE.moxi   a file that this one is made from: its hash goes\n"
    "                                 into the attribute `derived_from`. Repeatable\n"
    "      --file-written TIME        YYYY-MM-DDThh:mm:ssZ; now when left out\n"
    "A folder\n"
    "      --from DIR                 build the file from a folder that `moxi export\n"
    "                                 --all` wrote, instead of from single tables\n"
    "      --reencode                 nothing in the folder was changed: keep\n"
    "                                 file_written, file_writer, file_author and\n"
    "                                 derived_from of the original. Without this, the\n"
    "                                 new file names the original in derived_from\n"
    "Reading and writing\n"
    "  -o, --output FILE              the file to write; `-` is standard output\n"
    "      --no-wait                  fail when another program is writing that file;\n"
    "                                 without this, wait until it is done\n"
    "      --compression none|zstd[:LEVEL]\n"
    "                                 zstd:9 when left out; levels are 1 to 22\n"
    "      --chunk-cells N            divide matrices after about N stored cells;\n"
    "                                 4194304 when left out\n"
    "      --sep CHAR                 tab, comma, semicolon or a character. When left\n"
    "                                 out, tab or comma by what the header line holds\n"
    "      --no-quotes                quote marks in tables are plain text\n"
    "      --strict                   all files must name the same samples, and the\n"
    "                                 same features for each axis. Without this, an\n"
    "                                 axis holds all identifiers that any table names\n"
    "\n"
    "AXIS= may be left out when there is one feature axis, and NAME= when there is\n"
    "one matrix. The sample axis is called `sample`. An input file `-` is standard\n"
    "input.\n"
    "\n"
    "BIOM tables are read as they are, in JSON (`biom convert --to-json`) with the\n"
    "metadata that they hold, and as classic tables (`--to-tsv`). In a table, a last\n"
    "column called taxonomy, ConsensusLineage or similar, and a metadata column\n"
    "called Taxon or similar, is split at semicolons into the levels of a taxonomy.\n"
    "Rank prefixes (`g__`) are dropped, and names such as `unclassified` become\n"
    "missing values. Empty cells and NA are missing; so is NaN in a matrix.\n";

static const char HELP_ADD[] =
    "usage: moxi add FILE.moxi [options]\n"
    "\n"
    "Add matrices, tables and trees to a file, with the options of `moxi create`:\n"
    "\n"
    "  -m, --matrix NAME[:AXIS]=FILE  a matrix. AXIS can be one that the file has\n"
    "  -s, --samples FILE             more columns for the samples\n"
    "  -f, --features AXIS=FILE       more columns for an axis that the file has, or\n"
    "                                 that --matrix or --axis adds in this call. For a\n"
    "                                 new table: --table NAME=FILE\n"
    "      --subjects FILE, --table NAME=FILE, --axis NAME[:KIND]=FILE\n"
    "  -t, --tree AXIS[:NAME]=FILE    a tree\n"
    "      --default NAME             the matrix to use when none is named, in place of\n"
    "                                 the one that the file says: one of the file or of\n"
    "                                 this call\n"
    "\n"
    "and all that say how to read these and what they are; see `moxi help create`.\n"
    "\n"
    "A column that the file has as text, or as an enum, can become a reference to an\n"
    "axis of the file or to one that is added in the same call:\n"
    "\n"
    "      --type field/AXIS/COLUMN=ref(AXIS)\n"
    "                                 every value must be an identifier of that axis.\n"
    "                                 Missing values stay missing\n"
    "      --subject-key [AXIS=]COLUMN\n"
    "                                 the same for the column of the subjects, when the\n"
    "                                 axis of the subjects is added: with --subjects,\n"
    "                                 or, as with `create`, from the identifiers in a\n"
    "                                 column of a new table, to which those of the older\n"
    "                                 column are added. Without either, the column stays\n"
    "                                 text, and the history says so (`not_linked`). When\n"
    "                                 the file has the key already, --subjects is enough\n"
    "\n"
    "Every call adds a row to the history, with the time, this program, what was added\n"
    "and, in `inputs`, the hash of FILE.moxi as it was before. These go into the same\n"
    "row, and a column without one has a missing value:\n"
    "\n"
    "      --step-citation TEXT       what to cite for the step: a DOI or a full\n"
    "                                 reference. Repeatable\n"
    "      --step-input FILE.moxi     another moxi file that the step read. Its hash\n"
    "                                 goes into `inputs`, too. Repeatable\n"
    "      --step-environment TEXT    platform and versions of packages, preferably as\n"
    "                                 a JSON object\n"
    "      --step-duration SECONDS    how long the step took\n"
    "\n"
    "The options -o, --from, --reencode, --history and --derived-from are for `create`\n"
    "alone.\n"
    "\n"
    "Everything else in the file stays as it is and is not compressed again: axes get\n"
    "no new entries, so every identifier of a table for such an axis must be there. The\n"
    "structural keys of the file hold for new tables, too. The older file is replaced\n"
    "when the new one is complete and has been checked. The new one names the older\n"
    "one in `derived_from`.\n";

static const char HELP_EXPORT[] =
    "usage: moxi export FILE [what] [options]\n"
    "       moxi export FILE --all DIR\n"
    "\n"
    "What to write; the default matrix when none is given\n"
    "  -m, --matrix NAME         a matrix, with features in rows\n"
    "  -s, --samples             the metadata of the samples\n"
    "  -f, --features AXIS       the metadata of an axis\n"
    "      --matrix-rows NAME    the metadata of the rows of one matrix\n"
    "      --matrix-cols NAME    the metadata of its columns\n"
    "      --history             the processing steps\n"
    "  -t, --tree AXIS[:NAME]    a tree, in Newick format. NAME may be left out when\n"
    "                            the axis has one tree\n"
    "      --attributes          all attributes of the data, as a table. Those of the\n"
    "                            file itself (file_..., derived_from) are left out;\n"
    "                            `moxi info` shows them\n"
    "      --all DIR             everything, as text files in a new folder with a\n"
    "                            manifest, which `moxi create --from` reads\n"
    "Options\n"
    "  -o, --output FILE         where to write; standard output when left out\n"
    "      --biom[=table]        a matrix as a classic BIOM table, with a taxonomy\n"
    "                            column when its features have a taxonomy\n"
    "      --biom=json           a matrix as BIOM 1.0, with the metadata of its\n"
    "                            samples and features\n"
    "      --samples-in-rows     a matrix with samples in rows\n"
    "      --rows FROM-TO        only these rows of a matrix as it is stored, counted\n"
    "                            from 1. They are the samples, also where the text has\n"
    "                            them in columns, unless both axes are something else\n"
    "      --types               metadata with a line of types, `#moxi:types`, and\n"
    "                            the reasons for missing values, so that nothing is\n"
    "                            lost. QIIME 2 takes the line for a comment\n"
    "      --types=q2            with a `#q2:types` line instead\n"
    "      --nodes               a tree as a table of nodes, which holds everything\n"
    "      --sep CHAR            tab (the default), comma, semicolon or a character\n"
    "\n"
    "Missing values are written as NA in a matrix and as empty cells in metadata.\n"
    "Text that would be read back as something else is written in double quotes.\n";

static const char HELP_TYPES[] =
    "Types of columns and attributes, for --type, --attr, tables of attributes, and\n"
    "for a line in a table of metadata that begins with `#moxi:types`:\n"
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
    "  enum(a;b;c)         the same with these levels, in this order\n"
    "  ordered(a;b;c)      the same, ranked from low to high\n"
    "  ref(AXIS)           identifiers of entries of an axis\n"
    "  list(TYPE)          a list in every cell, as in a;b;c or [a;b;c]\n"
    "  reason(COLUMN)      not a field, but why values of another column are missing,\n"
    "                      as in not_collected. An enum type may follow the name:\n"
    "                      reason(age;enum(not_collected;not_provided))\n"
    "\n"
    "With auto, too, a column is an integer only when no value has a decimal point or\n"
    "an exponent. Text is never turned into an enum unless a type says so. enum16 or\n"
    "ordered32 fix the width of the codes. There are no lists of lists. The words of\n"
    "QIIME 2, categorical and numeric, mean string and number.\n"
    "\n"
    "In lists, levels and names in parentheses, a backslash before a semicolon, a\n"
    "bracket or another mark makes it an ordinary character. In a list, NA and an\n"
    "empty item are missing, and \"\" is an empty text.\n";

static const char HELP_INFO[] =
    "usage: moxi info [--json] FILE\n"
    "\n"
    "Summarize a file: attributes, axes and their fields, matrices, trees and\n"
    "hierarchies, the history, and how much is compressed. The data are not checked;\n"
    "see `moxi validate`.\n"
    "\n"
    "  --json    the same as `moxi dump`\n";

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

static const struct {
    const char *name, *help, *more, *last;
} COMMANDS[] = {{"create", HELP_CREATE, HELP_CREATE_TABLES, HELP_CREATE_2}, {"add", HELP_ADD, "", ""}, {"export", HELP_EXPORT, "", ""}, {"info", HELP_INFO, "", ""},
                {"validate", HELP_VALIDATE, "", ""}, {"dump", HELP_DUMP, "", ""}, {"types", HELP_TYPES, "", ""}};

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
    fputs("Attributes that the format defines, and the type that each has: a file in which one\n"
          "has another type is invalid. `strings` is a sequence of text, and `time` a date or a\n"
          "datetime. Any other key is your own, also one that is listed for another kind of\n"
          "owner, and is text unless a type is given.\n", stdout);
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
            fputs(COMMANDS[i].help, stdout);
            fputs(COMMANDS[i].more, stdout);
            fputs(COMMANDS[i].last, stdout);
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
    args a = {"validate", 0, 0, NULL, 0, NULL, {NULL, 0, 0}};
    const char *opt, *path;
    char err[256];
    int n = 0, bad = 0;
    a.argc = argc;
    a.argv = argv;
    while ((opt = next_arg(&a, &path)) != NULL || path != NULL) {
        moxi_file *f = NULL;
        int rc;
        if (opt != NULL) die_usage("validate", "unknown option '%s'", show(opt));
        n++;
        rc = try_open_moxi(path, &f, err, sizeof err);
        if (rc == MOXI_OK && (rc = moxi_validate(f)) != MOXI_OK) snprintf(err, sizeof err, "%s", moxi_errmsg(f));
        if (rc != MOXI_OK) {
            fprintf(stderr, "moxi: %s: %s%s%s\n", path, verdict(rc), *verdict(rc) != '\0' ? ": " : "", err);
            bad = 1;
        } else {
            printf("%s: valid\n", path);
        }
        moxi_close(f);
    }
    if (n == 0) die_usage("validate", "no file given");
    free(a.name.p);
    close_output(stdout, NULL);
    return bad;
}

static int cmd_dump(int argc, char **argv)
{
    args a = {"dump", 0, 0, NULL, 0, NULL, {NULL, 0, 0}};
    const char *opt, *path, *file = NULL;
    moxi_file *f;
    int bad;
    a.argc = argc;
    a.argv = argv;
    while ((opt = next_arg(&a, &path)) != NULL || path != NULL) {
        if (opt != NULL) die_usage("dump", "unknown option '%s'", show(opt));
        if (file != NULL) die_usage("dump", "one file at a time, please");
        file = path;
    }
    if (file == NULL) die_usage("dump", "no file given");
    f = open_moxi(file);
    if (moxi_validate(f) != MOXI_OK) die("%s: %s", file, moxi_errmsg(f));
    open_output(NULL);
    bad = cli_dump(f);
    moxi_close(f);
    free(a.name.p);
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
