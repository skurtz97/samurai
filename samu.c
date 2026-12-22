/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "arg.h"
#include "build.h"
#include "deps.h"
#include "env.h"
#include "exec.h"
#include "graph.h"
#include "log.h"
#include "os.h"
#include "parse.h"
#include "tool.h"
#include "util.h"

const char *argv0;

[[noreturn]] static void usage(void) {
    fprintf(stderr,
            "usage: %s [-C dir] [-f buildfile] [-j maxjobs] [-k maxfail] [-l "
            "maxload] [-n]\n",
            argv0);
    exit(2);
}

static char *getbuilddir(void) {
    struct string *builddir = envvar(rootenv, "builddir");
    if (!builddir)
        return nullptr;
    if (osmkdirs(builddir, false) < 0)
        exit(1);
    return builddir->s;
}

static void debugflag(const char *flag) {
    if (strcmp(flag, "explain") == 0)
        buildopts.explain = true;
    else if (strcmp(flag, "keepdepfile") == 0)
        buildopts.keepdepfile = true;
    else if (strcmp(flag, "keeprsp") == 0)
        buildopts.keeprsp = true;
    else
        fatal("unknown debug flag '%s'", flag);
}

static void loadflag(const char *flag) {
#ifdef HAVE_GETLOADAVG
    char *end = nullptr;
    errno = 0;
    double value = strtod(flag, &end);
    if (*end || value < 0 || errno != 0)
        fatal("invalid -l parameter");
    buildopts.maxload = value;
#else
    (void)flag;
    warn("job scheduling based on load average is not supported");
#endif
}

static void warnflag(const char *flag) {
    if (strcmp(flag, "dupbuild=err") == 0)
        parseopts.dupbuildwarn = false;
    else if (strcmp(flag, "dupbuild=warn") == 0)
        parseopts.dupbuildwarn = true;
    else
        fatal("unknown warning flag '%s'", flag);
}

static void jobsflag(const char *flag) {
    char *end = nullptr;
    long num = strtol(flag, &end, 10);
    if (*end || num < 0)
        fatal("invalid -j parameter");
    buildopts.maxjobs = num > 0 ? (size_t)num : SIZE_MAX;
}

static void parseenvargs(const char *env_in) {
    char *argvbuf[64];
    char **argv = argvbuf;

    if (!env_in)
        return;
    char *env = xmemdup(env_in, strlen(env_in) + 1);
    int argc = 1;
    argv[0] = nullptr;
    char *arg = strtok(env, " ");
    while (arg) {
        if ((size_t)argc >= COUNTOF(argvbuf) - 1)
            fatal("too many arguments in SAMUFLAGS");
        argv[argc++] = arg;
        arg = strtok(nullptr, " ");
    }
    argv[argc] = nullptr;

    ARGBEGIN {
    case 'j':
        jobsflag(EARGF(usage()));
        break;
    case 'v':
        buildopts.verbose = true;
        break;
    case 'l':
        loadflag(EARGF(usage()));
        break;
    default:
        fatal("invalid option in SAMUFLAGS");
    }
    ARGEND

    free(env);
}

static const char *progname(const char *arg, const char *def) {
    if (!arg)
        return def;
    const char *slash = strrchr(arg, '/');
    return slash ? slash + 1 : arg;
}

int main(int argc, char *argv[]) {
    const char *manifest = "build.ninja";
    const struct tool *tool = nullptr;

    osinit();
    argv0 = progname(argv[0], "samu");
    parseenvargs(getenv("SAMUFLAGS"));
    ARGBEGIN {
    case '-': {
        const char *arg = EARGF(usage());
        if (strcmp(arg, "version") == 0) {
            printf("%d.%d.0\n", NINJA_MAJOR, NINJA_MINOR);
            return 0;
        }
        if (strcmp(arg, "verbose") == 0)
            buildopts.verbose = true;
        else
            usage();
        break;
    }
    case 'C': {
        const char *arg = EARGF(usage());
        warn("entering directory '%s'", arg);
        oschdir(arg);
        break;
    }
    case 'd':
        debugflag(EARGF(usage()));
        break;
    case 'f':
        manifest = EARGF(usage());
        break;
    case 'j':
        jobsflag(EARGF(usage()));
        break;
    case 'k': {
        char *end = nullptr;
        long num = strtol(EARGF(usage()), &end, 10);
        if (*end)
            fatal("invalid -k parameter");
        buildopts.maxfail = num > 0 ? (size_t)num : SIZE_MAX;
        break;
    }
    case 'l':
        loadflag(EARGF(usage()));
        break;
    case 'n':
        buildopts.dryrun = true;
        break;
    case 't':
        tool = toolget(EARGF(usage()));
        goto argdone;
    case 'v':
        buildopts.verbose = true;
        break;
    case 'w':
        warnflag(EARGF(usage()));
        break;
    default:
        usage();
    }
    ARGEND
argdone:
    if (!buildopts.maxjobs) {
        long nproc = osnproc();
        switch (nproc) {
        case -1:
        case 0:
        case 1:
            buildopts.maxjobs = 2;
            break;
        case 2:
            buildopts.maxjobs = 3;
            break;
        default:
            buildopts.maxjobs = (size_t)nproc + 2;
            break;
        }
    }

    buildopts.statusfmt = getenv("NINJA_STATUS");
    if (!buildopts.statusfmt)
        buildopts.statusfmt = "[%s/%t] ";

    setvbuf(stdout, nullptr, _IOLBF, 0);

    int tries = 0;
retry:
    graphinit();
    envinit();
    parseinit();

    parse(manifest, rootenv);

    if (tool) {
        int rc = tool->run(argc, argv);
        exec_cleanup();
        return rc;
    }

    char *builddir = getbuilddir();
    loginit(builddir);
    depsinit(builddir);

    struct node *n = nodeget(manifest, 0);
    if (n && n->gen) {
        buildadd(n);
        if (n->dirty) {
            build();
            if ((n->gen->flags & FLAG_DIRTY_OUT) || n->gen->nprune > 0) {
                if (++tries > 100)
                    fatal("manifest '%s' dirty after 100 tries", manifest);
                if (!buildopts.dryrun)
                    goto retry;
            }
            buildreset();
        }
    }

    if (argc) {
        for (; *argv; ++argv) {
            n = nodeget(*argv, 0);
            if (!n)
                fatal("unknown target '%s'", *argv);
            buildadd(n);
        }
    } else {
        defaultnodes(buildadd);
    }
    build();
    logclose();
    depsclose();
    exec_print_procstat();
    exec_cleanup();

    return 0;
}
