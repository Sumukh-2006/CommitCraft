CC      ?= cc
CFLAGS  ?= -O2 -g
WARN    := -Wall -Wextra -Wshadow -Wstrict-prototypes
STD     := -std=gnu11 -D_GNU_SOURCE -D_DARWIN_C_SOURCE
PKGS    := libcrypto libcurl zlib
BREW    := $(shell command -v brew >/dev/null 2>&1 && brew --prefix)
PKG     := PKG_CONFIG_PATH="$(PKG_CONFIG_PATH):$(BREW)/opt/openssl@3/lib/pkgconfig:$(BREW)/opt/curl/lib/pkgconfig" pkg-config
INC     := $(shell $(PKG) --cflags $(PKGS))
LIBS    := $(shell $(PKG) --libs $(PKGS)) -lpthread
SRC     := $(wildcard src/*.c)
PREFIX  ?= /usr/local

build/craft: $(SRC:src/%.c=build/o/%.o)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)
build/o/%.o: src/%.c src/craft.h | build/o
	$(CC) $(STD) $(WARN) $(CFLAGS) $(INC) -c -o $@ $<
build/o:
	mkdir -p $@

# The same program with memory and undefined-behaviour checks, and the crash points switched on.
build/craft-check: $(SRC) src/craft.h | build/o
	$(CC) $(STD) $(WARN) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DCRAFT_FAULTS $(INC) -o $@ $(SRC) $(LIBS)

# Every test compares craft with the real git, so git and python3 are needed.
test: build/craft-check
	python3 tests/run.py
fuzz: build/fuzz
	python3 tests/seeds.py build/seeds && ASAN_OPTIONS=detect_leaks=0 build/fuzz 60 $$$$ build/seeds/*

install: build/craft
	install -d $(DESTDIR)$(PREFIX)/bin && install -m 755 build/craft $(DESTDIR)$(PREFIX)/bin/craft
clean:
	rm -rf build
.PHONY: test fuzz install clean

# tests/fuzz.c, with die() returning to the fuzzer. `make fuzz` works everywhere; build/libfuzzer needs a full clang.
FUZZ    := $(STD) $(WARN) -Wno-shadow -O1 -g -Dexit=fuzz_exit -Dmain=craft_main $(INC)
build/fuzz: tests/fuzz.c $(SRC) src/craft.h | build/o
	for f in $(SRC); do $(CC) $(FUZZ) -fsanitize=address,undefined -fno-sanitize-recover=all -include stdlib.h -c -o build/o/fuzz-$$(basename $$f .c).o $$f || exit 1; done
	$(CC) $(STD) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all $(INC) -o $@ tests/fuzz.c build/o/fuzz-*.o $(LIBS)
build/libfuzzer: tests/fuzz.c $(SRC) src/craft.h | build/o
	for f in $(SRC); do clang $(FUZZ) -fsanitize=address,undefined,fuzzer-no-link -fno-sanitize-recover=all -include stdlib.h -c -o build/o/lf-$$(basename $$f .c).o $$f || exit 1; done
	clang $(STD) -DLIBFUZZER -O1 -g -fsanitize=address,undefined,fuzzer -fno-sanitize-recover=all $(INC) -o $@ tests/fuzz.c build/o/lf-*.o $(LIBS)
