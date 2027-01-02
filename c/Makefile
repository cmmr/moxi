# Builds the moxi reference library, its tests and its command-line tools.
#
#   make            build everything into ../build
#   make test       run the unit tests, twice: the second time with the bytes
#                   of array data reversed, as on a host of the other byte order;
#                   read the test files from several threads; make datasets of
#                   them; write and read one file from several programs; and read
#                   and write BIOM tables
#   make tsan       the same with threads, under the thread sanitizer
#   make moxi       build only the command-line program, ../build/moxi
#   make test-cli   run its tests, and it on the files of ../testdata/manifest.tsv;
#                   PYTHON=... adds the checks by tools/pyref, also of 300
#                   random files, and of the published BIOM tables, runs the
#                   commands of ../docs/modelling-a-study.md, and loads the SQL that
#                   it writes into SQLite, and into DuckDB when PYTHON has it
#   make fuzz       run the reader on RUNS damaged files (100000), or, with
#                   SECONDS=..., for a time; best with CC and CFLAGS that turn
#                   on sanitizers, see .github/workflows/c.yml
#   make fuzz-biom  the same for the reader of BIOM tables, moxi_biom.c
#   make fuzz-newick  the same for the reader of Newick text
#   make libfuzzer  build ../build/libfuzzer (needs clang) and its first
#                   inputs, ../build/seeds
#   make clean
#
# SYSTEM_ZSTD=1 links the zstd of the system (1.4.0 or later) in place of the
# vendored one. Run `make clean` when changing it.
#
# zstd is compiled once into its own object; that is the slow part.

ifeq ($(origin CC),default)
CC       = gcc
endif
CFLAGS  ?= -O2
WARN     = -std=c99 -Wall -Wextra -pedantic
ifeq ($(SYSTEM_ZSTD),1)
INC      = -I. -DMOXI_SYSTEM_ZSTD
ZSTD     =
LIBS     = -lzstd -lm
else
INC      = -I. -Ivendor/zstd
ZSTD     = $(B)/zstd.o
LIBS     = -lm
endif
B        = ../build
EXE      =
THREADS  = -pthread
ifeq ($(OS),Windows_NT)
EXE      = .exe
THREADS  =
endif

TOOLS    = moxi_dump moxi_recode moxi_example moxi_results
CLI      = $(wildcard cli/*.c)
BINS     = $(B)/moxi$(EXE) $(B)/test_moxi$(EXE) $(B)/test_moxi_flip$(EXE) $(B)/test_threads$(EXE) $(B)/test_processes$(EXE) $(B)/test_datasets$(EXE) $(B)/test_biom$(EXE) $(addprefix $(B)/,$(addsuffix $(EXE),$(TOOLS)))

all: $(BINS)

$(B):
	mkdir -p $(B)

$(B)/zstd.o: vendor/zstd/zstd.c | $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/moxi.o: moxi.c moxi.h | $(B)
	$(CC) $(CFLAGS) $(WARN) $(INC) -c $< -o $@

$(B)/test_moxi$(EXE): tests/test_moxi.c $(B)/moxi.o $(ZSTD)
	$(CC) $(CFLAGS) $(WARN) $(INC) $^ $(LIBS) -o $@

$(B)/moxi_flip.o: moxi.c moxi.h | $(B)
	$(CC) $(CFLAGS) $(WARN) $(INC) -DMOXI_TEST_FLIP_ORDER -c $< -o $@

$(B)/test_moxi_flip$(EXE): tests/test_moxi.c $(B)/moxi_flip.o $(ZSTD)
	$(CC) $(CFLAGS) $(WARN) $(INC) -DMOXI_TEST_FLIP_ORDER $^ $(LIBS) -o $@

$(B)/test_threads$(EXE): tests/test_threads.c tests/threads.h $(B)/moxi.o $(ZSTD)
	$(CC) $(CFLAGS) $(WARN) $(INC) $< $(B)/moxi.o $(ZSTD) $(LIBS) $(THREADS) -o $@

$(B)/test_biom$(EXE): tests/test_biom.c moxi_biom.c moxi_biom.h $(B)/moxi.o $(ZSTD)
	$(CC) $(CFLAGS) $(WARN) $(INC) $< $(B)/moxi.o $(ZSTD) $(LIBS) -o $@

$(B)/test_datasets$(EXE): tests/test_datasets.c $(B)/moxi.o $(ZSTD)
	$(CC) $(CFLAGS) $(WARN) $(INC) $^ $(LIBS) -o $@

$(B)/test_processes$(EXE): tests/test_processes.c $(B)/moxi.o $(ZSTD)
	$(CC) $(CFLAGS) $(WARN) $(INC) $^ $(LIBS) -o $@

$(B)/moxi_biom.o: moxi_biom.c moxi_biom.h moxi.h | $(B)
	$(CC) $(CFLAGS) $(WARN) $(INC) -c $< -o $@

$(B)/moxi$(EXE): $(CLI) $(wildcard cli/*.h) moxi.h $(B)/moxi.o $(B)/moxi_biom.o $(ZSTD)
	$(CC) $(CFLAGS) $(WARN) $(INC) $(CLI) $(B)/moxi.o $(B)/moxi_biom.o $(ZSTD) $(LIBS) -o $@

$(B)/moxi_dump$(EXE): cli/dump.c

$(B)/%$(EXE): tools/%.c $(B)/moxi.o $(ZSTD)
	$(CC) $(CFLAGS) $(WARN) $(INC) $< $(B)/moxi.o $(ZSTD) $(LIBS) -o $@

# What several threads read: every small file, and two that have work in them.
SHARED   = ../testdata/moxi/hmp50.moxi ../testdata/moxi/panama-soil.moxi $(wildcard ../testdata/valid/*.moxi)

test: $(B)/test_moxi$(EXE) $(B)/test_moxi_flip$(EXE) $(B)/test_threads$(EXE) $(B)/test_processes$(EXE) $(B)/test_datasets$(EXE) $(B)/test_biom$(EXE) $(B)/moxi_results$(EXE)
	$(B)/test_moxi$(EXE)
	$(B)/test_moxi_flip$(EXE)
	$(B)/test_datasets$(EXE) $(SHARED)
	$(B)/moxi_results$(EXE) $(B)/results.moxi
	$(B)/test_biom$(EXE)
	$(B)/test_threads$(EXE) $(SHARED)
	rm -rf $(B)/processes && mkdir $(B)/processes
	cd $(B)/processes && ../test_processes$(EXE)

# Everything in one go and in a folder of its own: objects with and without a
# sanitizer do not mix.
TSAN     = -O1 -g -fsanitize=thread -fno-omit-frame-pointer
tsan:
	mkdir -p $(B)/tsan
	$(CC) $(TSAN) $(WARN) $(INC) -c moxi.c -o $(B)/tsan/moxi.o
	$(if $(ZSTD),$(CC) $(TSAN) -c vendor/zstd/zstd.c -o $(B)/tsan/zstd.o)
	$(CC) $(TSAN) $(WARN) $(INC) tests/test_threads.c $(B)/tsan/*.o $(LIBS) $(THREADS) -o $(B)/tsan/test_threads
	$(B)/tsan/test_threads $(SHARED)

moxi: $(B)/moxi$(EXE)

test-cli: moxi
	bash tests/run_corpus.sh $(B)/moxi$(EXE)
	bash cli/tests/run_tests.sh $(B)/moxi$(EXE) $(PYTHON)
ifneq ($(PYTHON),)
	$(PYTHON) cli/tests/check_roundtrip.py $(B)/moxi$(EXE)
	$(PYTHON) cli/tests/check_biom.py $(B)/moxi$(EXE)
	$(PYTHON) cli/tests/check_docs.py $(B)/moxi$(EXE)
	$(PYTHON) cli/tests/check_sql.py $(B)/moxi$(EXE)
endif

# The first inputs of the fuzzer: small files that hold one of everything, with
# and without compression, a real one, the valid test files, and what earlier
# runs have found. The
# program does not free what it holds when it ends, which is no leak.
$(B)/seeds: $(B)/moxi$(EXE) $(B)/moxi_example$(EXE) $(wildcard tests/fuzz/*.moxi)
	rm -rf $@
	mkdir -p $@
	$(B)/moxi_example$(EXE) $@/example.moxi
	$(B)/moxi_example$(EXE) $@/example-none.moxi --none
	ASAN_OPTIONS=detect_leaks=0 $(B)/moxi$(EXE) create $@/everything.moxi --from cli/tests/data/everything --chunk-cells 5
	ASAN_OPTIONS=detect_leaks=0 $(B)/moxi$(EXE) create $@/everything-none.moxi --from cli/tests/data/everything --compression none
	cp ../testdata/moxi/hmp50.moxi ../testdata/valid/*.moxi $(wildcard tests/fuzz/*.moxi) $@/

$(B)/fuzz_moxi$(EXE): tests/fuzz/fuzz_moxi.c moxi.c moxi.h $(ZSTD) | $(B)
	$(CC) $(CFLAGS) $(WARN) $(INC) $< $(ZSTD) $(LIBS) -o $@

RUNS    ?= 100000
fuzz: $(B)/fuzz_moxi$(EXE) $(B)/seeds
	$(B)/fuzz_moxi$(EXE) $(if $(SECONDS),--seconds $(SECONDS),--runs $(RUNS)) --seed $(or $(SEED),1) $(B)/seeds/*.moxi

$(B)/fuzz_biom$(EXE): tests/fuzz/fuzz_biom.c moxi_biom.c moxi_biom.h $(B)/moxi.o $(ZSTD)
	$(CC) $(CFLAGS) $(WARN) $(INC) tests/fuzz/fuzz_biom.c moxi_biom.c $(B)/moxi.o $(ZSTD) $(LIBS) -o $@

BIOMS    = $(addprefix cli/tests/data/,biom_rich.json biom_format.json biom.tsv biom1.json biom_taxon.json)
fuzz-biom: $(B)/fuzz_biom$(EXE)
	$(B)/fuzz_biom$(EXE) $(if $(SECONDS),--seconds $(SECONDS),--runs $(RUNS)) --seed $(or $(SEED),1) $(BIOMS)

$(B)/fuzz_newick$(EXE): tests/fuzz/fuzz_newick.c $(B)/moxi.o $(ZSTD)
	$(CC) $(CFLAGS) $(WARN) $(INC) tests/fuzz/fuzz_newick.c $(B)/moxi.o $(ZSTD) $(LIBS) -o $@

fuzz-newick: $(B)/fuzz_newick$(EXE)
	$(B)/fuzz_newick$(EXE) $(if $(SECONDS),--seconds $(SECONDS),--runs $(RUNS)) --seed $(or $(SEED),1) tests/fuzz/trees.nwk

# Checksums are most of the work, and not what is looked for: they run without
# the sanitizers here (they have them in `make fuzz`).
FUZZSAN  = -O2 -g -fsanitize-ignorelist=tests/fuzz/checksums.txt -fsanitize-coverage-ignorelist=tests/fuzz/checksums.txt -fno-omit-frame-pointer -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined
libfuzzer: $(B)/seeds
	clang $(FUZZSAN) $(WARN) $(INC) -DMOXI_LIBFUZZER tests/fuzz/fuzz_moxi.c $(if $(ZSTD),vendor/zstd/zstd.c) $(LIBS) -o $(B)/libfuzzer$(EXE)

clean:
	rm -f $(B)/moxi.o $(B)/moxi_biom.o $(B)/moxi_flip.o $(B)/zstd.o $(BINS) $(B)/fuzz_moxi$(EXE) $(B)/fuzz_biom$(EXE) $(B)/fuzz_newick$(EXE) $(B)/libfuzzer$(EXE)
	rm -rf $(B)/seeds $(B)/tsan $(B)/processes

.PHONY: all moxi test tsan test-cli fuzz fuzz-biom fuzz-newick libfuzzer clean
