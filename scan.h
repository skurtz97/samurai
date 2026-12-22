/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_SCAN_H
#define SAMU_SCAN_H

#include <stddef.h>
#include <stdio.h>
#include "util.h"

enum token : int {
    BUILD,
    DEFAULT,
    INCLUDE,
    POOL,
    RULE,
    SUBNINJA,
    VARIABLE,
};

struct scanner {
    FILE *f;
    const char *path;
    int chr, line, col;
};

extern struct evalstring **paths;
extern size_t npaths;

void scaninit(struct scanner *, const char *);
void scanclose(struct scanner *);

[[noreturn]] void scanerror(struct scanner *, const char *, ...)
    PRINTFLIKE(2, 3);
int scankeyword(struct scanner *, char **);
char *scanname(struct scanner *);
struct evalstring *scanstring(struct scanner *, bool);
void scanpaths(struct scanner *);
void scanchar(struct scanner *, int);
int scanpipe(struct scanner *, int);
bool scanindent(struct scanner *);
void scannewline(struct scanner *);

#endif /* SAMU_SCAN_H */
