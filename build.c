/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "build.h"
#include "deps.h"
#include "env.h"
#include "exec.h"
#include "graph.h"
#include "log.h"
#include "os.h"
#include "util.h"

struct job {
    struct string *cmd;
    struct edge *edge;
    struct buffer buf;
    size_t next;
    pid_t pid;
    int fd;
    bool failed;
};

struct buildoptions buildopts = {.maxfail = 1};
static struct edge *work;
static size_t nstarted, nfinished, ntotal;
static bool consoleused;
static struct timespec starttime;
static int sigfd[2];

void buildreset(void) {
    for (struct edge *e = alledges; e; e = e->allnext)
        e->flags &= ~FLAG_WORK;
}

/* returns whether n1 is newer than n2, or false if n1 is nullptr */
static bool isnewer(const struct node *n1, const struct node *n2) {
    return n1 && n1->mtime > n2->mtime;
}

/* returns whether this output node is dirty in relation to the newest input */
static bool isdirty(struct node *n, const struct node *newest, bool generator,
                    bool restat) {
    struct edge *e = n->gen;
    if (e->rule == &phonyrule) {
        if (n->mtime == MTIME_MISSING) {
            if (e->nin == 0) {
                if (buildopts.explain)
                    warn("explain %s: phony and no inputs", n->path->s);
                return true;
            }
            if (newest)
                n->mtime = newest->mtime;
        }
        return false;
    }
    if (n->mtime == MTIME_MISSING) {
        if (buildopts.explain)
            warn("explain %s: missing", n->path->s);
        return true;
    }
    if (newest && isnewer(newest, n) &&
        (!restat || n->logmtime == MTIME_MISSING)) {
        if (buildopts.explain) {
            warn("explain %s: older than input '%s': %" PRId64 " vs %" PRId64,
                 n->path->s, newest->path->s, n->mtime, newest->mtime);
        }
        return true;
    }
    if (n->logmtime == MTIME_MISSING) {
        if (!generator) {
            if (buildopts.explain)
                warn("explain %s: no record in .ninja_log", n->path->s);
            return true;
        }
    } else if (newest && n->logmtime < newest->mtime) {
        if (buildopts.explain) {
            warn("explain %s: recorded mtime is older than input '%s': "
                 "%" PRId64 " vs %" PRId64,
                 n->path->s, newest->path->s, n->logmtime, newest->mtime);
        }
        return true;
    }
    if (generator)
        return false;
    edgehash(e);
    if (e->hash == n->hash)
        return false;
    if (buildopts.explain)
        warn("explain %s: command line changed", n->path->s);
    return true;
}

/* add an edge to the work queue */
static void queue(struct edge *e) {
    struct edge **front = &work;

    if (e->pool && e->rule != &phonyrule) {
        if (e->pool->numjobs == e->pool->maxjobs)
            front = &e->pool->work;
        else
            ++e->pool->numjobs;
    }
    e->worknext = *front;
    *front = e;
}

void buildadd(struct node *n) {
    struct edge *e = n->gen;
    if (!e) {
        if (n->mtime == MTIME_UNKNOWN)
            nodestat(n);
        if (n->mtime == MTIME_MISSING)
            fatal("file is missing and not created by any action: '%s'",
                  n->path->s);
        n->dirty = false;
        return;
    }
    if (e->flags & FLAG_CYCLE)
        fatal("dependency cycle involving '%s'", n->path->s);
    if (e->flags & FLAG_WORK)
        return;
    e->flags |= FLAG_CYCLE | FLAG_WORK;
    for (size_t i = 0; i < e->nout; ++i) {
        struct node *out = e->out[i];
        out->dirty = false;
        if (out->mtime == MTIME_UNKNOWN)
            nodestat(out);
    }
    depsload(e);
    e->nblock = 0;
    struct node *newest = nullptr;
    for (size_t i = 0; i < e->nin; ++i) {
        struct node *in = e->in[i];
        buildadd(in);
        if (i < e->inorderidx) {
            if (in->dirty)
                e->flags |= FLAG_DIRTY_IN;
            if (in->mtime != MTIME_MISSING && !isnewer(newest, in))
                newest = in;
        }
        if (in->dirty || (in->gen && in->gen->nblock > 0))
            ++e->nblock;
    }
    bool generator = edgevar(e, "generator", true) != nullptr;
    bool restat = edgevar(e, "restat", true) != nullptr;
    for (size_t i = 0; i < e->nout && !(e->flags & FLAG_DIRTY_OUT); ++i) {
        struct node *out = e->out[i];
        if (isdirty(out, newest, generator, restat)) {
            out->dirty = true;
            e->flags |= FLAG_DIRTY_OUT;
        }
    }
    if (e->flags & FLAG_DIRTY) {
        for (size_t i = 0; i < e->nout; ++i) {
            struct node *out = e->out[i];
            if (buildopts.explain && !out->dirty) {
                if (e->flags & FLAG_DIRTY_IN)
                    warn("explain %s: input is dirty", out->path->s);
                else if (e->flags & FLAG_DIRTY_OUT)
                    warn("explain %s: output of generating action is dirty",
                         out->path->s);
            }
            out->dirty = true;
        }
    }
    if (!(e->flags & FLAG_DIRTY_OUT))
        e->nprune = e->nblock;
    if (e->flags & FLAG_DIRTY) {
        if (e->nblock == 0)
            queue(e);
        if (e->rule != &phonyrule)
            ++ntotal;
    }
    e->flags &= ~FLAG_CYCLE;
}

static size_t formatstatus(char *buf, size_t len) {
    size_t ret = 0;
    struct timespec endtime = {};

    for (const char *fmt = buildopts.statusfmt; *fmt; ++fmt) {
        if (*fmt != '%') {
            if (len > 1) {
                *buf++ = *fmt;
                --len;
            }
            ++ret;
            continue;
        }
        ++fmt;
        if (*fmt == '%') {
            if (len > 1) {
                *buf++ = *fmt;
                --len;
            }
            ++ret;
            continue;
        }
        int n = 0;
        switch (*fmt) {
        case 's':
            n = snprintf(buf, len, "%zu", nstarted);
            break;
        case 'f':
            n = snprintf(buf, len, "%zu", nfinished);
            break;
        case 't':
            n = snprintf(buf, len, "%zu", ntotal);
            break;
        case 'r':
            n = snprintf(buf, len, "%zu", nstarted - nfinished);
            break;
        case 'u':
            n = snprintf(buf, len, "%zu", ntotal - nstarted);
            break;
        case 'p':
            n = snprintf(buf, len, "%3zu%%", 100 * nfinished / ntotal);
            break;
        case 'o': {
            if (clock_gettime(CLOCK_MONOTONIC, &endtime) != 0) {
                warn("clock_gettime:");
                break;
            }
            double elapsed =
                (double)(endtime.tv_sec - starttime.tv_sec) +
                0.000000001 * (double)(endtime.tv_nsec - starttime.tv_nsec);
            n = snprintf(buf, len, "%.1f", (double)nfinished / elapsed);
            break;
        }
        case 'e': {
            if (clock_gettime(CLOCK_MONOTONIC, &endtime) != 0) {
                warn("clock_gettime:");
                break;
            }
            double elapsed =
                (double)(endtime.tv_sec - starttime.tv_sec) +
                0.000000001 * (double)(endtime.tv_nsec - starttime.tv_nsec);
            n = snprintf(buf, len, "%.3f", elapsed);
            break;
        }
        case 'c':
        case 'w':
        case 'E':
        case 'W':
        case 'P':
            n = snprintf(buf, len, "?");
            break;
        default:
            fatal("unknown placeholder '%%%c' in $NINJA_STATUS", *fmt);
        }
        if (n < 0)
            fatal("snprintf:");
        size_t un = (size_t)n;
        ret += un;
        if (un > len)
            un = len;
        buf += un;
        len -= un;
    }
    if (len > 0)
        *buf = '\0';
    return ret;
}

static void printstatus(struct edge *e, const struct string *cmd) {
    char status[256];
    const struct string *description =
        buildopts.verbose ? nullptr : edgevar(e, "description", true);
    if (!description || description->n == 0)
        description = cmd;
    formatstatus(status, sizeof(status));
    fputs(status, stdout);
    puts(description->s);
}

static void nodedone(struct node *n, bool prune) {
    for (size_t i = 0; i < n->nuse; ++i) {
        struct edge *e = n->use[i];
        if (!(e->flags & FLAG_WORK))
            continue;
        if (!(e->flags & (prune ? FLAG_DIRTY_OUT : FLAG_DIRTY)) &&
            --e->nprune == 0) {
            for (size_t j = 0; j < e->nout; ++j)
                nodedone(e->out[j], true);
            if ((e->flags & FLAG_DIRTY) && e->rule != &phonyrule)
                --ntotal;
        } else if (--e->nblock == 0) {
            queue(e);
        }
    }
}

static bool shouldprune(struct edge *e, struct node *n, int64_t old) {
    if (old != n->mtime)
        return false;
    struct node *newest = nullptr;
    for (size_t i = 0; i < e->inorderidx; ++i) {
        struct node *in = e->in[i];
        nodestat(in);
        if (in->mtime != MTIME_MISSING && !isnewer(newest, in))
            newest = in;
    }
    if (newest)
        n->logmtime = newest->mtime;

    return true;
}

static void edgedone(struct edge *e) {
    bool restat = edgevar(e, "restat", true) != nullptr;
    for (size_t i = 0; i < e->nout; ++i) {
        struct node *n = e->out[i];
        int64_t old = n->mtime;
        nodestat(n);
        n->logmtime = n->mtime == MTIME_MISSING ? 0 : n->mtime;
        nodedone(n, restat && shouldprune(e, n, old));
    }
    struct string *rspfile = edgevar(e, "rspfile", false);
    if (rspfile && !buildopts.keeprsp)
        remove(rspfile->s);
    edgehash(e);
    depsrecord(e);
    for (size_t i = 0; i < e->nout; ++i) {
        struct node *n = e->out[i];
        n->hash = e->hash;
        logrecord(n);
    }
}

static void releasepool(struct edge *e) {
    if (!e->pool)
        return;
    struct pool *p = e->pool;
    if (p == &consolepool)
        consoleused = false;
    if (p->work) {
        struct edge *nextedge = p->work;
        p->work = p->work->worknext;
        nextedge->worknext = work;
        work = nextedge;
    } else {
        --p->numjobs;
    }
}

/* Return codes for jobstart():
 *  >= 0 : spawned async job; return value is pollable pipe read fd
 *  -1   : failed (either failed to start, or synchronous builtin failed)
 *  -2   : synchronous in-process builtin completed with exit status 0
 */
enum : int {
    JOB_FAILED = -1,
    JOB_BUILTIN_OK = -2,
};

static int jobstart(struct job *j, struct edge *e) {
    int fd[2] = {-1, -1};
    struct string *rspfile = nullptr;

    ++nstarted;
    for (size_t i = 0; i < e->nout; ++i) {
        struct node *n = e->out[i];
        if (n->mtime == MTIME_MISSING && osmkdirs(n->path, true) < 0)
            return JOB_FAILED;
    }
    rspfile = edgevar(e, "rspfile", false);
    if (rspfile) {
        struct string *content = edgevar(e, "rspfile_content", true);
        if (writefile(rspfile->s, content) < 0)
            return JOB_FAILED;
    }

    struct string *cmd = edgevar(e, "command", true);
    if (!consoleused)
        printstatus(e, cmd);

    struct exec_plan plan = {};
    exec_plan_build(&plan, cmd->s, e->pool != &consolepool);

    if (plan.kind == EXEC_BUILTIN) {
        ++procstats.builtins;
        struct buffer errbuf = {};
        int rc = exec_run_builtin(&plan, &errbuf);
        exec_plan_free(&plan);
        ++nfinished;
        if (errbuf.len > 0 && (!consoleused || rc != 0))
            fwrite(errbuf.data, 1, errbuf.len, stdout);
        free(errbuf.data);
        releasepool(e);
        if (rc != 0) {
            warn("job failed with status %d: %s", rc, cmd->s);
            if (rspfile && !buildopts.keeprsp)
                remove(rspfile->s);
            return JOB_FAILED;
        }
        edgedone(e);
        return JOB_BUILTIN_OK;
    }

    char *sh_argv[4] = {"/bin/sh", "-c", cmd->s, nullptr};
    const char *exec_path = plan.kind == EXEC_DIRECT ? plan.path : "/bin/sh";
    char *const *exec_argv = plan.kind == EXEC_DIRECT ? plan.argv : sh_argv;
    char *const *exec_envp = plan.kind == EXEC_DIRECT ? plan.envp : nullptr;

    if (ospipe(fd, exec_path) < 0) {
        warn("pipe:");
        exec_plan_free(&plan);
        goto err1;
    }

    j->edge = e;
    j->cmd = cmd;
    j->fd = fd[0];

    int outfd = e->pool == &consolepool ? -1 : fd[1];
    j->pid = osspawn(exec_path, exec_argv, exec_envp, outfd);
    if (plan.kind == EXEC_DIRECT)
        ++procstats.direct_spawns;
    else
        ++procstats.shell_spawns;
    exec_plan_free(&plan);

    if (j->pid == -1)
        goto err2;
    close(fd[1]);

    j->failed = false;
    if (e->pool == &consolepool)
        consoleused = true;

    return j->fd;

err2:
    close(fd[0]);
    close(fd[1]);
err1:
    if (rspfile && !buildopts.keeprsp)
        remove(rspfile->s);
    return JOB_FAILED;
}

static void jobdone(struct job *j) {
    int status = 0;

    ++nfinished;
    if (waitpid(j->pid, &status, 0) < 0) {
        warn("waitpid %d:", (int)j->pid);
        j->failed = true;
    } else if (WIFEXITED(status)) {
        if (WEXITSTATUS(status) != 0) {
            warn("job failed with status %d: %s", WEXITSTATUS(status),
                 j->cmd->s);
            j->failed = true;
        }
    } else if (WIFSIGNALED(status)) {
        warn("job terminated due to signal %d: %s", WTERMSIG(status),
             j->cmd->s);
        j->failed = true;
    } else {
        warn("job status unknown: %s", j->cmd->s);
        j->failed = true;
    }
    close(j->fd);
    if (j->buf.len && (!consoleused || j->failed))
        fwrite(j->buf.data, 1, j->buf.len, stdout);
    j->buf.len = 0;
    struct edge *e = j->edge;
    releasepool(e);
    if (!j->failed)
        edgedone(e);
}

/* returns whether a job still has work to do. if not, sets j->failed */
static bool jobwork(struct job *j) {
    if (j->buf.cap - j->buf.len < BUFSIZ / 2) {
        size_t newcap;
        if (ckd_add(&newcap, j->buf.cap, (size_t)BUFSIZ)) {
            warn("output buffer overflow");
            goto kill;
        }
        char *newdata = realloc(j->buf.data, newcap);
        if (!newdata) {
            warn("realloc:");
            goto kill;
        }
        j->buf.cap = newcap;
        j->buf.data = newdata;
    }
    ssize_t n = read(j->fd, j->buf.data + j->buf.len, j->buf.cap - j->buf.len);
    if (n > 0) {
        j->buf.len += (size_t)n;
        return true;
    }
    if (n == 0)
        goto done;
    warn("read:");

kill:
    kill(j->pid, SIGTERM);
    j->failed = true;
done:
    jobdone(j);

    return false;
}

static double queryload(void) {
#ifdef HAVE_GETLOADAVG
    double load = 0.0;

    if (getloadavg(&load, 1) == -1) {
        warn("getloadavg:");
        load = 100.0;
    }

    return load;
#else
    return 0.0;
#endif
}

static void catchsig(int sig) {
    ssize_t ignored = write(sigfd[1], &sig, sizeof(sig));
    (void)ignored;
}

void build(void) {
    static const int sigs[] = {
        SIGHUP,
        SIGINT,
        SIGQUIT,
        SIGTERM,
    };
    struct job *jobs = nullptr;
    struct pollfd *fds = nullptr;
    size_t next = 0;
    size_t jobslen = 0;
    size_t maxjobs = buildopts.maxjobs;
    size_t numjobs = 0;
    size_t numfail = 0;

    if (ntotal == 0) {
        warn("nothing to do");
        return;
    }

    if (pipe(sigfd) != 0)
        fatal("pipe:");
    if (fcntl(sigfd[0], F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(sigfd[1], F_SETFD, FD_CLOEXEC) != 0)
        fatal("fcntl CLOEXEC:");
    struct sigaction sa = {};
    sa.sa_handler = catchsig;
    sa.sa_flags = SA_RESTART;
    for (size_t i = 0; i < COUNTOF(sigs); ++i) {
        if (sigaction(sigs[i], &sa, nullptr) != 0)
            warn("sigaction %d:", sigs[i]);
    }

    clock_gettime(CLOCK_MONOTONIC, &starttime);
    formatstatus(nullptr, 0);

    nstarted = 0;
    for (;;) {
        if (buildopts.maxload > 0.0)
            maxjobs = queryload() > buildopts.maxload ? 1 : buildopts.maxjobs;
        while (work && numjobs < maxjobs && numfail < buildopts.maxfail) {
            struct edge *e = work;
            work = work->worknext;
            if (e->rule != &phonyrule && buildopts.dryrun) {
                ++nstarted;
                printstatus(e, edgevar(e, "command", true));
                ++nfinished;
            }
            if (e->rule == &phonyrule || buildopts.dryrun) {
                for (size_t i = 0; i < e->nout; ++i)
                    nodedone(e->out[i], false);
                continue;
            }
            if (next == jobslen) {
                jobslen = jobslen ? jobslen * 2 : 8;
                if (jobslen > buildopts.maxjobs)
                    jobslen = buildopts.maxjobs;
                jobs = xreallocarray(jobs, jobslen, sizeof(jobs[0]));
                fds = xreallocarray(fds, jobslen + 1, sizeof(fds[0]));
                size_t i;
                for (i = next; i < jobslen; ++i) {
                    jobs[i].buf.data = nullptr;
                    jobs[i].buf.len = 0;
                    jobs[i].buf.cap = 0;
                    jobs[i].next = i + 1;
                    fds[i].fd = -1;
                    fds[i].events = POLLIN;
                }
                fds[i].fd = sigfd[0];
                fds[i].events = POLLIN;
            }
            int rc = jobstart(&jobs[next], e);
            if (rc == JOB_BUILTIN_OK) {
                continue;
            }
            if (rc == JOB_FAILED) {
                warn("job failed to start");
                ++numfail;
            } else {
                fds[next].fd = rc;
                next = jobs[next].next;
                ++numjobs;
            }
        }
        if (numjobs == 0)
            break;
        for (;;) {
            if (poll(fds, (nfds_t)(jobslen + 1), 5000) >= 0)
                break;
            if (errno != EINTR)
                fatal("poll:");
        }
        if (fds[jobslen].revents & POLLIN) {
            int sig = 0;
            ssize_t ret = read(sigfd[0], &sig, sizeof(sig));
            if (ret == -1)
                fatal("read signal:");
            if (ret != (ssize_t)sizeof(sig))
                fatal("read signal: unexpected size");
            warn("received signal: %s", osstrsignal(sig));
            for (size_t i = 0; i < jobslen; ++i) {
                if (fds[i].fd != -1)
                    kill(jobs[i].pid, sig);
            }
            sa = (struct sigaction){};
            sa.sa_handler = SIG_DFL;
            sigaction(sig, &sa, nullptr);
            raise(sig);
            exit(128 + sig);
        }
        for (size_t i = 0; i < jobslen; ++i) {
            if (!fds[i].revents || jobwork(&jobs[i]))
                continue;
            --numjobs;
            jobs[i].next = next;
            fds[i].fd = -1;
            next = i;
            if (jobs[i].failed)
                ++numfail;
        }
    }
    close(sigfd[0]);
    close(sigfd[1]);
    for (size_t i = 0; i < jobslen; ++i)
        free(jobs[i].buf.data);
    free(jobs);
    free(fds);
    if (numfail > 0) {
        if (numfail < buildopts.maxfail)
            fatal("cannot make progress due to previous errors");
        else if (numfail > 1)
            fatal("subcommands failed");
        else
            fatal("subcommand failed");
    }
    ntotal = 0;
}
