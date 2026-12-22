/*
 * Copyright (c) 2026 Sean Kurtz
 * Direct command execution, cached $PATH resolution, in-process trivial
 * builtins, and SAMU_PROCSTAT accounting for z/OS process economics.
 * See LICENSE for copyright details.
 */
#ifndef SAMU_EXEC_H
#define SAMU_EXEC_H

#include <stddef.h>
#include <sys/types.h>

struct buffer;

enum exec_kind : unsigned {
    EXEC_SHELL = 0,   /* fall back to /bin/sh -c */
    EXEC_DIRECT = 1,  /* spawn resolved binary directly without /bin/sh */
    EXEC_BUILTIN = 2, /* run trivial command in-process (zero processes) */
};

enum builtin_kind : unsigned {
    BI_NONE = 0,
    BI_NOOP,  /* : or true */
    BI_RM_F,  /* rm -f paths... */
    BI_MKDIR, /* mkdir -p dirs... */
    BI_TOUCH, /* touch files... */
};

struct exec_plan {
    enum exec_kind kind;
    enum builtin_kind builtin;
    const char *path; /* resolved executable path (not owned) */
    char **argv; /* null-terminated argv (owned, elements point into buf) */
    size_t argc;
    char **envp; /* nullptr = inherit environ; otherwise owned array */
    char *buf;   /* contiguous backing storage for argv/env strings */
};

struct procstat {
    size_t direct_spawns;
    size_t shell_spawns;
    size_t builtins;
    size_t path_hits;
    size_t path_misses;
};

extern struct procstat procstats;

/* Parse a command string into an execution plan. If allow_builtin is false
 * (e.g. console pool), builtins are downgraded to direct/shell execution. */
void exec_plan_build(struct exec_plan *plan, const char *cmd,
                     bool allow_builtin);

/* Free memory owned by an execution plan. */
void exec_plan_free(struct exec_plan *plan);

/* Run an EXEC_BUILTIN plan synchronously in-process. Returns 0 on success,
 * non-zero on failure (appending any diagnostic to errbuf). */
int exec_run_builtin(const struct exec_plan *plan, struct buffer *errbuf);

/* Free the $PATH lookup cache (e.g. at exit for clean heap checks). */
void exec_cleanup(void);

/* Print SAMU_PROCSTAT=1 summary to stderr if enabled. */
void exec_print_procstat(void);

#endif /* SAMU_EXEC_H */
