# Builds the moxi reference library, its tests and its command-line tools.
#
#   make            build everything into ../build
#   make test       run the unit tests, twice: the second time with the bytes
#                   of array data reversed, as on a host of the other byte order
#   make moxi       build only the command-line program, ../build/moxi
#   make test-cli   run its tests; PYTHON=... adds the checks by tools/pyref,
#                   also of 300 random files
#   make clean
#
# zstd is compiled once into its own object; that is the slow part.

ifeq ($(origin CC),default)
CC       = gcc
endif
CFLAGS  ?= -O2
WARN     = -std=c99 -Wall -Wextra -pedantic
INC      = -I. -Ivendor/zstd
B        = ../build
EXE      =
ifeq ($(OS),Windows_NT)
EXE      = .exe
endif

TOOLS    = moxi_dump moxi_recode moxi_example
CLI      = $(wildcard cli/*.c)
BINS     = $(B)/moxi$(EXE) $(B)/test_moxi$(EXE) $(B)/test_moxi_flip$(EXE) $(addprefix $(B)/,$(addsuffix $(EXE),$(TOOLS)))

all: $(BINS)

$(B):
	mkdir -p $(B)

$(B)/zstd.o: vendor/zstd/zstd.c | $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/moxi.o: moxi.c moxi.h | $(B)
	$(CC) $(CFLAGS) $(WARN) $(INC) -c $< -o $@

$(B)/test_moxi$(EXE): tests/test_moxi.c $(B)/moxi.o $(B)/zstd.o
	$(CC) $(CFLAGS) $(WARN) $(INC) $^ -lm -o $@

$(B)/moxi_flip.o: moxi.c moxi.h | $(B)
	$(CC) $(CFLAGS) $(WARN) $(INC) -DMOXI_TEST_FLIP_ORDER -c $< -o $@

$(B)/test_moxi_flip$(EXE): tests/test_moxi.c $(B)/moxi_flip.o $(B)/zstd.o
	$(CC) $(CFLAGS) $(WARN) $(INC) -DMOXI_TEST_FLIP_ORDER $^ -lm -o $@

$(B)/moxi$(EXE): $(CLI) $(wildcard cli/*.h) moxi.h $(B)/moxi.o $(B)/zstd.o
	$(CC) $(CFLAGS) $(WARN) $(INC) $(CLI) $(B)/moxi.o $(B)/zstd.o -lm -o $@

$(B)/moxi_dump$(EXE): cli/dump.c

$(B)/%$(EXE): tools/%.c $(B)/moxi.o $(B)/zstd.o
	$(CC) $(CFLAGS) $(WARN) $(INC) $< $(B)/moxi.o $(B)/zstd.o -o $@

test: $(B)/test_moxi$(EXE) $(B)/test_moxi_flip$(EXE)
	$(B)/test_moxi$(EXE)
	$(B)/test_moxi_flip$(EXE)

moxi: $(B)/moxi$(EXE)

test-cli: moxi
	bash cli/tests/run_tests.sh $(B)/moxi$(EXE) $(PYTHON)
ifneq ($(PYTHON),)
	$(PYTHON) cli/tests/check_roundtrip.py $(B)/moxi$(EXE)
endif

clean:
	rm -f $(B)/moxi.o $(B)/moxi_flip.o $(B)/zstd.o $(BINS)

.PHONY: all moxi test test-cli clean
