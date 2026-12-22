/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "graph.h"
#include "log.h"
#include "os.h"
#include "util.h"

static FILE *logfile;
static const char logname[] = ".ninja_log";
static const char logtmpname[] = ".ninja_log.tmp";
static const char logfmt[] = "# ninja log v%d\n";
static constexpr int LOG_VER = 7;

static char *nextfield(char **end) {
    char *s = *end;

    if (!*s) {
        warn("corrupt build log: missing field");
        return nullptr;
    }
    *end += strcspn(*end, "\t\n");
    if (**end)
        *(*end)++ = '\0';

    return s;
}

void loginit(const char *builddir) {
    int ver = 0;
    char *logpath = nullptr;
    char *logtmppath = nullptr;
    const char *lp = logname;
    const char *ltp = logtmpname;
    size_t nline = 0;
    size_t nentry = 0;
    struct buffer buf = {};

    if (logfile)
        fclose(logfile);
    if (builddir) {
        xasprintf(&logpath, "%s/%s", builddir, logname);
        lp = logpath;
    }
    logfile = fopen(lp, "r+");
    if (!logfile) {
        if (errno != ENOENT)
            fatal("open %s:", lp);
        goto rewrite;
    }
    osfileopen_text(fileno(logfile));
    setvbuf(logfile, nullptr, _IOLBF, 0);
    if (fscanf(logfile, logfmt, &ver) < 1)
        goto rewrite;
    if (ver != LOG_VER)
        goto rewrite;

    for (;;) {
        if (buf.cap - buf.len < BUFSIZ) {
            buf.cap = buf.cap ? buf.cap * 2 : BUFSIZ;
            buf.data = xreallocarray(buf.data, buf.cap, 1);
        }
        buf.data[buf.cap - 2] = '\0';
        if (!fgets(buf.data + buf.len, (int)(buf.cap - buf.len), logfile))
            break;
        if (buf.data[buf.cap - 2] && buf.data[buf.cap - 2] != '\n') {
            buf.len = buf.cap - 1;
            continue;
        }
        ++nline;
        char *p = buf.data;
        buf.len = 0;
        if (!nextfield(&p)) /* start time */
            continue;
        if (!nextfield(&p)) /* end time */
            continue;
        char *s = nextfield(&p); /* mtime (used for restat) */
        if (!s)
            continue;
        char *end = nullptr;
        int64_t mtime = strtoll(s, &end, 10);
        if (*end) {
            warn("corrupt build log: invalid mtime");
            continue;
        }
        s = nextfield(&p); /* output path */
        if (!s)
            continue;
        struct node *n = nodeget(s, 0);
        if (!n || !n->gen)
            continue;
        if (n->logmtime == MTIME_MISSING)
            ++nentry;
        n->logmtime = mtime;
        s = nextfield(&p); /* command hash */
        if (!s)
            continue;
        n->hash = strtoull(s, &end, 16);
        if (*end) {
            warn("corrupt build log: invalid hash for '%s'", n->path->s);
            continue;
        }
    }
    free(buf.data);
    if (ferror(logfile)) {
        warn("build log read:");
        goto rewrite;
    }
    if (nline <= 100 || nline <= 3 * nentry) {
        free(logpath);
        return;
    }

rewrite:
    if (logfile)
        fclose(logfile);
    if (builddir) {
        xasprintf(&logtmppath, "%s/%s", builddir, logtmpname);
        ltp = logtmppath;
    }
    logfile = fopen(ltp, "w");
    if (!logfile)
        fatal("open %s:", ltp);
    osfiletag_text(fileno(logfile));
    setvbuf(logfile, nullptr, _IOLBF, 0);
    fprintf(logfile, logfmt, LOG_VER);
    if (nentry > 0) {
        for (struct edge *e = alledges; e; e = e->allnext) {
            for (size_t i = 0; i < e->nout; ++i) {
                struct node *n = e->out[i];
                if (!n->hash)
                    continue;
                logrecord(n);
            }
        }
    }
    fflush(logfile);
    if (ferror(logfile))
        fatal("build log write failed");
    if (rename(ltp, lp) < 0)
        fatal("build log rename:");
    free(logpath);
    free(logtmppath);
}

void logclose(void) {
    if (!logfile)
        return;
    fflush(logfile);
    if (ferror(logfile))
        fatal("build log write failed");
    fclose(logfile);
    logfile = nullptr;
}

void logrecord(struct node *n) {
    fprintf(logfile, "0\t0\t%" PRId64 "\t%s\t%" PRIx64 "\n", n->logmtime,
            n->path->s, n->hash);
}
