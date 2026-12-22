.POSIX:
.PHONY: all zos zos-check zos-install asan check format format-check tidy install clean

VERSION = 1.2-zos.1
OS = posix
PREFIX = /usr/local
BINDIR = $(PREFIX)/bin
MANDIR = $(PREFIX)/share/man

CC = clang
WARN = -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes \
	-Wconversion -Wpedantic -Werror
CFLAGS = -O3
CPPFLAGS =
ALL_CFLAGS = -std=c23 $(CFLAGS) $(WARN) $(CPPFLAGS)
LDFLAGS =
LDLIBS =

ZCC = /usr/lpp/IBM/cnw/v2r2/openxl/bin/ibm-clang
ZCPPFLAGS = -D_XOPEN_SOURCE=600 -D_POSIX_C_SOURCE=200809L -D_ALL_SOURCE \
	-D_EXT -D_OPEN_SYS_FILE_EXT=1 -D_OPEN_SYS_EXT=1
ZCFLAGS = -O3 -m64 -mzos-target=zosv3r1 -fzos-le-char-mode=ascii
ZLDFLAGS = -m64 -mzos-target=zosv3r1 -fzos-le-char-mode=ascii

COMMON_SRC = \
	build.c \
	deps.c \
	env.c \
	exec.c \
	graph.c \
	htab.c \
	log.c \
	parse.c \
	samu.c \
	scan.c \
	tool.c \
	tree.c \
	util.c

ALL_SRC = $(COMMON_SRC) os-posix.c os-zos.c

OBJ = \
	build.o \
	deps.o \
	env.o \
	exec.o \
	graph.o \
	htab.o \
	log.o \
	parse.o \
	samu.o \
	scan.o \
	tool.o \
	tree.o \
	util.o \
	os-$(OS).o

HDR = \
	arg.h \
	build.h \
	deps.h \
	env.h \
	exec.h \
	graph.h \
	htab.h \
	log.h \
	os.h \
	parse.h \
	scan.h \
	tool.h \
	tree.h \
	util.h

all: samu

.c.o:
	$(CC) $(ALL_CFLAGS) -c -o $@ $<

samu: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

$(OBJ): $(HDR)

zos:
	$(MAKE) OS=zos CC="$(ZCC)" CFLAGS="$(ZCFLAGS)" CPPFLAGS="$(ZCPPFLAGS)" LDFLAGS="$(ZLDFLAGS)" LDLIBS="" samu

zos-check: zos
	SAMU=./samu sh tests/run.sh

zos-install: zos
	$(MAKE) OS=zos CC="$(ZCC)" CFLAGS="$(ZCFLAGS)" CPPFLAGS="$(ZCPPFLAGS)" LDFLAGS="$(ZLDFLAGS)" LDLIBS="" PREFIX="$(PREFIX)" DESTDIR="$(DESTDIR)" install

asan: $(COMMON_SRC) os-posix.c $(HDR)
	$(CC) -std=c23 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
		$(WARN) -o samu-asan $(COMMON_SRC) os-posix.c $(LDLIBS)
	ASAN_OPTIONS=detect_leaks=0 SAMU=./samu-asan sh tests/run.sh

check: samu
	SAMU=./samu sh tests/run.sh

format:
	clang-format -i $(ALL_SRC) $(HDR)

format-check:
	clang-format --dry-run --Werror $(ALL_SRC) $(HDR)

tidy:
	clang-tidy $(COMMON_SRC) os-posix.c -- -std=c23 $(WARN)

install: samu samu.1
	mkdir -p $(DESTDIR)$(BINDIR)
	cp samu $(DESTDIR)$(BINDIR)/samu
	chmod 755 $(DESTDIR)$(BINDIR)/samu
	mkdir -p $(DESTDIR)$(MANDIR)/man1
	cp samu.1 $(DESTDIR)$(MANDIR)/man1/samu.1

clean:
	rm -rf build tests/out samu samu-* *.o *.txt
