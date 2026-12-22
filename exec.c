/*
 * Copyright (c) 2026 Sean Kurtz
 * Direct command execution, cached $PATH resolution, in-process trivial
 * builtins, and SAMU_PROCSTAT accounting for z/OS process economics.
 *
 * On z/OS, spawning /bin/sh -c for every build edge adds an entire extra
 * process/enclave (often EBCDIC) plus shell parsing and repeated PATH stat()s.
 * Most Ninja build commands (compiler/linker/archiver invocations, and CMake's
 * `: && tool ...` pattern) need no shell at all. Trivial commands (`:`, `true`,
 * `rm -f`, `mkdir -p`, `touch`) need no process at all.
 *
 * See LICENSE for copyright details.
 */
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "exec.h"
#include "htab.h"
#include "os.h"
#include "util.h"

extern char **environ;

struct procstat procstats;

struct path_entry {
    char *key;
    char *val; /* nullptr if not found */
};

static struct hashtable *pathcache;

static void delpathval(void *p) {
    struct path_entry *e = p;
    if (!e)
        return;
    free(e->key);
    free(e->val);
    free(e);
}

void exec_cleanup(void) {
    delhtab(pathcache, delpathval);
    pathcache = nullptr;
}

void exec_print_procstat(void) {
    const char *v = getenv("SAMU_PROCSTAT");
    if (!v || strcmp(v, "1") != 0)
        return;
    size_t total = procstats.path_hits + procstats.path_misses;
    fprintf(stderr,
            "samu: procstat: direct=%zu shell=%zu builtin=%zu "
            "path_cache=%zu/%zu\n",
            procstats.direct_spawns, procstats.shell_spawns, procstats.builtins,
            procstats.path_hits, total);
}

static bool is_shell_meta(char c) {
    switch (c) {
    case '|':
    case '&':
    case ';':
    case '<':
    case '>':
    case '(':
    case ')':
    case '`':
    case '$':
    case '*':
    case '?':
    case '[':
    case ']':
    case '~':
    case '#':
    case '\n':
    case '\r':
    case '{':
    case '}':
        return true;
    default:
        return false;
    }
}

static bool is_shell_keyword_or_builtin(const char *s) {
    static const char *const reserved[] = {
        ":",     "true",    "false", "cd",     "export",  "set",      "unset",
        "if",    "for",     "while", "until",  "case",    "exec",     "eval",
        ".",     "source",  "umask", "ulimit", "exit",    "return",   "shift",
        "trap",  "wait",    "echo",  "printf", "test",    "[",        "pwd",
        "read",  "command", "type",  "alias",  "unalias", "readonly", "local",
        "times", "hash",    "jobs",  "fg",     "bg",      "kill",
    };
    for (size_t i = 0; i < COUNTOF(reserved); ++i) {
        if (strcmp(s, reserved[i]) == 0)
            return true;
    }
    return false;
}

static bool is_env_assignment(const char *tok) {
    if (!isalpha((unsigned char)tok[0]) && tok[0] != '_')
        return false;
    const char *p = tok + 1;
    while (*p && *p != '=') {
        if (!isalnum((unsigned char)*p) && *p != '_')
            return false;
        ++p;
    }
    return *p == '=';
}

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t')
        ++p;
    return p;
}

/* Strip CMake/Meson's leading `: && ` or `true && ` no-op prefix. */
static const char *strip_noop_prefix(const char *p) {
    for (;;) {
        p = skip_ws(p);
        const char *q = nullptr;
        if (p[0] == ':' && (p[1] == ' ' || p[1] == '\t'))
            q = p + 1;
        else if (strncmp(p, "true", 4) == 0 && (p[4] == ' ' || p[4] == '\t'))
            q = p + 4;
        else
            return p;
        q = skip_ws(q);
        if (q[0] != '&' || q[1] != '&')
            return p;
        q = skip_ws(q + 2);
        if (*q == '\0')
            return p;
        p = q;
    }
}

static const char *resolve_path(const char *cmd) {
    if (!pathcache)
        pathcache = mkhtab(64);

    size_t cmdlen = strlen(cmd);
    struct hashtablekey k;
    htabkey(&k, cmd, cmdlen);
    struct path_entry *cached = htabget(pathcache, &k);
    if (cached) {
        ++procstats.path_hits;
        return cached->val;
    }
    ++procstats.path_misses;

    const char *pathenv = getenv("PATH");
    if (!pathenv)
        pathenv = "/bin:/usr/bin";

    char *found = nullptr;
    const char *p = pathenv;
    for (;;) {
        const char *colon = strchr(p, ':');
        size_t dirlen = colon ? (size_t)(colon - p) : strlen(p);
        const char *dir = dirlen ? p : ".";
        if (dirlen == 0)
            dirlen = 1;

        size_t full_len;
        if (dirlen > 4096 || ckd_add(&full_len, dirlen, cmdlen) ||
            ckd_add(&full_len, full_len, (size_t)2))
            fatal("PATH entry too long");
        char *cand = xmalloc(full_len);
        memcpy(cand, dir, dirlen);
        // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound): dirlen < full_len
        cand[dirlen] = '/';
        memcpy(cand + dirlen + 1, cmd, cmdlen + 1);

        struct stat st;
        if (stat(cand, &st) == 0 && S_ISREG(st.st_mode) &&
            access(cand, X_OK) == 0) {
            found = cand;
            break;
        }
        free(cand);
        if (!colon)
            break;
        p = colon + 1;
    }

    /* Key must live as long as the table; store both key and val in entry. */
    struct path_entry *ent = xmalloc(sizeof(*ent));
    ent->key = xmemdup(cmd, cmdlen + 1);
    ent->val = found;
    htabkey(&k, ent->key, cmdlen);
    void **slot = htabput(pathcache, &k);
    *slot = ent;
    return found;
}

static char **build_merged_env(char *const *overrides, size_t noverrides) {
    size_t base_n = 0;
    if (environ) {
        while (environ[base_n])
            ++base_n;
    }
    char **envp =
        xreallocarray(nullptr, base_n + noverrides + 1, sizeof(char *));
    size_t out = 0;
    for (size_t i = 0; i < base_n; ++i)
        envp[out++] = environ[i];

    for (size_t i = 0; i < noverrides; ++i) {
        const char *eq = strchr(overrides[i], '=');
        size_t keylen = (size_t)(eq - overrides[i]) + 1;
        bool replaced = false;
        for (size_t j = 0; j < out; ++j) {
            if (strncmp(envp[j], overrides[i], keylen) == 0) {
                envp[j] = overrides[i];
                replaced = true;
                break;
            }
        }
        if (!replaced)
            envp[out++] = overrides[i];
    }
    envp[out] = nullptr;
    return envp;
}

static enum builtin_kind match_builtin(size_t argc, char *const argv[]) {
    if (argc == 0)
        return BI_NONE;
    const char *cmd = argv[0];
    if (strcmp(cmd, ":") == 0 || strcmp(cmd, "true") == 0)
        return BI_NOOP;

    if (strcmp(cmd, "rm") == 0) {
        bool saw_f = false;
        bool end_opts = false;
        for (size_t i = 1; i < argc; ++i) {
            const char *a = argv[i];
            if (!end_opts && a[0] == '-' && a[1] != '\0') {
                if (strcmp(a, "--") == 0) {
                    end_opts = true;
                    continue;
                }
                for (const char *f = a + 1; *f; ++f) {
                    if (*f != 'f')
                        return BI_NONE;
                    saw_f = true;
                }
            } else {
                end_opts = true;
                if (a[0] == '\0')
                    return BI_NONE;
            }
        }
        return saw_f ? BI_RM_F : BI_NONE;
    }

    if (strcmp(cmd, "mkdir") == 0) {
        bool saw_p = false;
        bool end_opts = false;
        size_t npaths = 0;
        for (size_t i = 1; i < argc; ++i) {
            const char *a = argv[i];
            if (!end_opts && a[0] == '-' && a[1] != '\0') {
                if (strcmp(a, "--") == 0) {
                    end_opts = true;
                    continue;
                }
                for (const char *f = a + 1; *f; ++f) {
                    if (*f != 'p')
                        return BI_NONE;
                    saw_p = true;
                }
            } else {
                end_opts = true;
                if (a[0] == '\0')
                    return BI_NONE;
                ++npaths;
            }
        }
        return (saw_p && npaths > 0) ? BI_MKDIR : BI_NONE;
    }

    if (strcmp(cmd, "touch") == 0) {
        bool end_opts = false;
        size_t npaths = 0;
        for (size_t i = 1; i < argc; ++i) {
            const char *a = argv[i];
            if (!end_opts && a[0] == '-' && a[1] != '\0') {
                if (strcmp(a, "--") == 0) {
                    end_opts = true;
                    continue;
                }
                return BI_NONE;
            }
            end_opts = true;
            if (a[0] == '\0')
                return BI_NONE;
            ++npaths;
        }
        return npaths > 0 ? BI_TOUCH : BI_NONE;
    }

    return BI_NONE;
}

void exec_plan_build(struct exec_plan *plan, const char *cmd,
                     bool allow_builtin) {
    *plan = (struct exec_plan){.kind = EXEC_SHELL, .builtin = BI_NONE};
    if (!cmd || *cmd == '\0')
        return;

    const char *p = strip_noop_prefix(cmd);
    p = skip_ws(p);
    if (*p == '\0')
        return;

    struct buffer buf = {};
    size_t *offsets = nullptr;
    bool *quoted_before_eq = nullptr;
    size_t ntok = 0;
    size_t cap = 0;

    while (*p) {
        p = skip_ws(p);
        if (*p == '\0')
            break;

        if (ntok == cap) {
            cap = cap ? cap * 2 : 16;
            offsets = xreallocarray(offsets, cap, sizeof(offsets[0]));
            quoted_before_eq = xreallocarray(quoted_before_eq, cap,
                                             sizeof(quoted_before_eq[0]));
        }
        offsets[ntok] = buf.len;
        quoted_before_eq[ntok] = false;
        bool saw_eq = false;

        while (*p && *p != ' ' && *p != '\t') {
            if (*p == '\'') {
                if (!saw_eq)
                    quoted_before_eq[ntok] = true;
                ++p;
                while (*p && *p != '\'')
                    bufadd(&buf, *p++);
                if (*p != '\'')
                    goto fallback;
                ++p;
            } else if (*p == '"') {
                if (!saw_eq)
                    quoted_before_eq[ntok] = true;
                ++p;
                while (*p && *p != '"') {
                    if (*p == '$' || *p == '`' || *p == '!')
                        goto fallback;
                    if (*p == '\\') {
                        char nextc = p[1];
                        if (nextc == '"' || nextc == '\\') {
                            bufadd(&buf, nextc);
                            p += 2;
                            continue;
                        }
                        if (nextc == '$' || nextc == '`' || nextc == '\n' ||
                            nextc == '\0')
                            goto fallback;
                    }
                    bufadd(&buf, *p++);
                }
                if (*p != '"')
                    goto fallback;
                ++p;
            } else if (*p == '\\') {
                if (!saw_eq)
                    quoted_before_eq[ntok] = true;
                char nextc = p[1];
                if (nextc == '\0' || nextc == '\n')
                    goto fallback;
                bufadd(&buf, nextc);
                p += 2;
            } else if (is_shell_meta(*p)) {
                goto fallback;
            } else {
                if (*p == '=')
                    saw_eq = true;
                bufadd(&buf, *p++);
            }
        }
        bufadd(&buf, '\0');
        ++ntok;
    }

    if (ntok == 0)
        goto fallback;

    /* Separate leading VAR=val assignments from argv. */
    size_t nenv = 0;
    bool overrides_path = false;
    while (nenv < ntok && !quoted_before_eq[nenv] &&
           is_env_assignment(buf.data + offsets[nenv])) {
        if (strncmp(buf.data + offsets[nenv], "PATH=", 5) == 0)
            overrides_path = true;
        ++nenv;
    }

    if (nenv == ntok)
        goto fallback;

    size_t argc = ntok - nenv;
    char **argv = xreallocarray(nullptr, argc + 1, sizeof(char *));
    for (size_t i = 0; i < argc; ++i)
        argv[i] = buf.data + offsets[nenv + i];
    argv[argc] = nullptr;

    /* Check in-process builtins first (zero processes!). */
    if (allow_builtin && nenv == 0) {
        enum builtin_kind bi = match_builtin(argc, argv);
        if (bi != BI_NONE) {
            free(offsets);
            free(quoted_before_eq);
            plan->kind = EXEC_BUILTIN;
            plan->builtin = bi;
            plan->argv = argv;
            plan->argc = argc;
            plan->buf = buf.data;
            return;
        }
    }

    if (is_shell_keyword_or_builtin(argv[0])) {
        free(argv);
        goto fallback;
    }

    const char *resolved = nullptr;
    if (strchr(argv[0], '/')) {
        resolved = argv[0];
    } else if (overrides_path) {
        free(argv);
        goto fallback;
    } else {
        resolved = resolve_path(argv[0]);
        if (!resolved) {
            free(argv);
            goto fallback;
        }
    }

    char **envp = nullptr;
    if (nenv > 0) {
        char **overrides = xreallocarray(nullptr, nenv, sizeof(char *));
        for (size_t i = 0; i < nenv; ++i)
            overrides[i] = buf.data + offsets[i];
        envp = build_merged_env(overrides, nenv);
        free(overrides);
    }

    free(offsets);
    free(quoted_before_eq);
    plan->kind = EXEC_DIRECT;
    plan->builtin = BI_NONE;
    plan->path = resolved;
    plan->argv = argv;
    plan->argc = argc;
    plan->envp = envp;
    plan->buf = buf.data;
    return;

fallback:
    free(offsets);
    free(quoted_before_eq);
    free(buf.data);
}

void exec_plan_free(struct exec_plan *plan) {
    free(plan->argv);
    free(plan->envp);
    free(plan->buf);
    *plan = (struct exec_plan){};
}

static void errbuf_appendf(struct buffer *errbuf, const char *fmt, ...)
    PRINTFLIKE(2, 3);

static void errbuf_appendf(struct buffer *errbuf, const char *fmt, ...) {
    char tmp[512];
    va_list ap;

    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0)
        return;
    size_t len = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1;
    for (size_t i = 0; i < len; ++i)
        bufadd(errbuf, tmp[i]);
}

int exec_run_builtin(const struct exec_plan *plan, struct buffer *errbuf) {
    switch (plan->builtin) {
    case BI_NOOP:
        return 0;
    case BI_RM_F: {
        bool end_opts = false;
        int rc = 0;
        for (size_t i = 1; i < plan->argc; ++i) {
            const char *a = plan->argv[i];
            if (!end_opts && a[0] == '-' && a[1] != '\0') {
                if (strcmp(a, "--") == 0)
                    end_opts = true;
                continue;
            }
            end_opts = true;
            if (unlink(a) < 0 && errno != ENOENT) {
                errbuf_appendf(errbuf, "rm: cannot remove '%s': %s\n", a,
                               strerror(errno));
                rc = 1;
            }
        }
        return rc;
    }
    case BI_MKDIR: {
        bool end_opts = false;
        int rc = 0;
        for (size_t i = 1; i < plan->argc; ++i) {
            const char *a = plan->argv[i];
            if (!end_opts && a[0] == '-' && a[1] != '\0') {
                if (strcmp(a, "--") == 0)
                    end_opts = true;
                continue;
            }
            end_opts = true;
            size_t len = strlen(a);
            struct string *s = mkstr(len);
            memcpy(s->s, a, len + 1);
            if (osmkdirs(s, false) < 0)
                rc = 1;
            free(s);
        }
        return rc;
    }
    case BI_TOUCH: {
        bool end_opts = false;
        int rc = 0;
        for (size_t i = 1; i < plan->argc; ++i) {
            const char *a = plan->argv[i];
            if (!end_opts && strcmp(a, "--") == 0) {
                end_opts = true;
                continue;
            }
            end_opts = true;
            if (ostouch(a) < 0) {
                errbuf_appendf(errbuf, "touch: cannot touch '%s': %s\n", a,
                               strerror(errno));
                rc = 1;
            }
        }
        return rc;
    }
    case BI_NONE:
        return 1;
    }
    return 1;
}
