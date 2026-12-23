# Builds the moxi reference library, its tests and its command-line tools.
#
#   make            build everything into ../build
#   make test       run the unit tests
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
BINS     = $(B)/test_moxi$(EXE) $(addprefix $(B)/,$(addsuffix $(EXE),$(TOOLS)))

all: $(BINS)

$(B):
	mkdir -p $(B)

$(B)/zstd.o: vendor/zstd/zstd.c | $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/moxi.o: moxi.c moxi.h | $(B)
	$(CC) $(CFLAGS) $(WARN) $(INC) -c $< -o $@

$(B)/test_moxi$(EXE): tests/test_moxi.c $(B)/moxi.o $(B)/zstd.o
	$(CC) $(CFLAGS) $(WARN) $(INC) $^ -lm -o $@

$(B)/%$(EXE): tools/%.c $(B)/moxi.o $(B)/zstd.o
	$(CC) $(CFLAGS) $(WARN) $(INC) $^ -o $@

test: $(B)/test_moxi$(EXE)
	$(B)/test_moxi$(EXE)

clean:
	rm -f $(B)/moxi.o $(B)/zstd.o $(BINS)

.PHONY: all test clean
