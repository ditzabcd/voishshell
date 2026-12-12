SHELL := /bin/sh
CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic -fno-common
CPPFLAGS ?= -D_POSIX_C_SOURCE=200809L -Iinclude
LDFLAGS ?=
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

SRCS := src/main.c \
        src/environment.c \
        src/arithmetic.c \
        src/shell.c \
        src/terminal.c \
        src/history.c \
        src/parser.c \
        src/executor.c \
        src/builtins.c \
        src/jobs.c \
        src/completion.c

OBJS := $(SRCS:.c=.o)
TARGET := voish

.PHONY: all clean install uninstall release test test-heredoc test-runtime test-terminal test-sanitize

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $(TARGET)

src/%.o: src/%.c include/voish.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

release: clean
	$(MAKE) CFLAGS="-std=c11 -O3 -flto -Wall -Wextra -Wpedantic -fno-common -DNDEBUG" LDFLAGS="-flto -Wl,--gc-sections -s"

install: $(TARGET)
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)

test: $(TARGET)
	python3 tests/compatibility.py --voish ./$(TARGET)

test-heredoc: $(TARGET)
	python3 tests/compatibility.py --voish ./$(TARGET) --group redirection --group legacy-heredoc

test-runtime: $(TARGET)
	python3 tests/runtime.py --voish ./$(TARGET)

test-terminal: $(TARGET)
	python3 tests/terminal_rendering.py --voish ./$(TARGET)

test-sanitize:
	@task_root="$${TMPDIR:-/tmp}"; test ! -d /tmp/opencode || task_root=/tmp/opencode; \
	task_dir=$$(mktemp -d "$$task_root/voish-sanitize-XXXXXX") || exit 1; \
	trap 'rm -f "$$task_dir/voish"; rmdir "$$task_dir"' EXIT; \
	$(CC) $(CPPFLAGS) -std=c11 -O1 -g -Wall -Wextra -Wpedantic \
	-fsanitize=address,undefined -fno-omit-frame-pointer -no-pie $(SRCS) -o "$$task_dir/voish" && \
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
	python3 tests/compatibility.py --voish "$$task_dir/voish" && \
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
	python3 tests/runtime.py --voish "$$task_dir/voish" --adversarial-only && \
	ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
	python3 tests/terminal_rendering.py --voish "$$task_dir/voish"

clean:
	rm -f $(OBJS) $(TARGET)
