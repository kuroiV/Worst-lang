CC = gcc
CFLAGS = -std=c11 -O2 -Wall -Wextra -Werror -Isrc
SRCS = src/main.c src/indent.c src/lexer.c src/parser.c src/sema.c src/codegen_x86_64.c src/codegen_c.c src/codegen_wasm.c src/codegen_arm64.c src/fmt.c src/ir_ssa.c
OBJS = $(SRCS:.c=.o)
TARGET = worst

all: $(TARGET)

$(TARGET): $(SRCS) src/worst.h
	$(CC) $(CFLAGS) $(SRCS) -o $(TARGET)

test: $(TARGET)
	python3 tests/run_tests.py

bench: $(TARGET)
	python3 benchmarks/run_benchmarks.py

FUZZ_SECONDS ?= 60
fuzz: $(TARGET)
	python3 tests/fuzz_stress.py --duration-seconds $(FUZZ_SECONDS)

check: $(TARGET)
	python3 -m py_compile tools/worst_lsp.py tests/run_tests.py tests/fuzz_stress.py benchmarks/run_benchmarks.py

install: $(TARGET)
	mkdir -p "$(DESTDIR)$(PREFIX)/bin" "$(DESTDIR)$(PREFIX)/share/worst/std"
	install -m 0755 $(TARGET) "$(DESTDIR)$(PREFIX)/bin/worst"
	cp -R std/. "$(DESTDIR)$(PREFIX)/share/worst/std/"

uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/bin/worst"
	rm -rf "$(DESTDIR)$(PREFIX)/share/worst"

PREFIX ?= /usr/local

clean:
	rm -f $(TARGET) src/*.o a.out worst_fs_test.bin

.PHONY: all test bench fuzz check install uninstall clean
