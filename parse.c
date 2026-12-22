/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "env.h"
#include "graph.h"
#include "parse.h"
#include "scan.h"
#include "util.h"

struct parseoptions parseopts;
static struct node **deftarg;
static size_t ndeftarg;

void parseinit(void) {
    free(deftarg);
    deftarg = nullptr;
    ndeftarg = 0;
}

static void parselet(struct scanner *s, struct evalstring **val) {
    scanchar(s, '=');
    *val = scanstring(s, false);
    scannewline(s);
}

static void parserule(struct scanner *s, struct environment *env) {
    bool hascommand = false;
    bool hasrspfile = false;
    bool hasrspcontent = false;

    struct rule *r = mkrule(scanname(s));
    scannewline(s);
    while (scanindent(s)) {
        char *var = scanname(s);
        struct evalstring *val = nullptr;
        parselet(s, &val);
        ruleaddvar(r, var, val);
        if (!val)
            continue;
        if (strcmp(var, "command") == 0)
            hascommand = true;
        else if (strcmp(var, "rspfile") == 0)
            hasrspfile = true;
        else if (strcmp(var, "rspfile_content") == 0)
            hasrspcontent = true;
    }
    if (!hascommand)
        fatal("rule '%s' has no command", r->name);
    if (hasrspfile != hasrspcontent)
        fatal("rule '%s' has rspfile and no rspfile_content or vice versa",
              r->name);
    envaddrule(env, r);
}

static void parseedge(struct scanner *s, struct environment *env) {
    struct edge *e = mkedge(env);

    scanpaths(s);
    e->outimpidx = npaths;
    if (scanpipe(s, 1))
        scanpaths(s);
    e->nout = npaths;
    if (e->nout == 0)
        scanerror(s, "expected output path");
    scanchar(s, ':');
    char *name = scanname(s);
    e->rule = envrule(env, name);
    if (!e->rule)
        fatal("undefined rule '%s'", name);
    free(name);
    scanpaths(s);
    e->inimpidx = npaths - e->nout;
    int p = scanpipe(s, 1 | 2);
    if (p == 1) {
        scanpaths(s);
        p = scanpipe(s, 2);
    }
    e->inorderidx = npaths - e->nout;
    if (p == 2)
        scanpaths(s);
    e->nin = npaths - e->nout;
    scannewline(s);
    while (scanindent(s)) {
        name = scanname(s);
        struct evalstring *str = nullptr;
        parselet(s, &str);
        struct string *val = enveval(env, str);
        envaddvar(e->env, name, val);
    }

    e->out = xreallocarray(nullptr, e->nout, sizeof(e->out[0]));
    struct evalstring **path = paths;
    for (size_t i = 0; i < e->nout; ++path) {
        struct string *val = enveval(e->env, *path);
        canonpath(val);
        struct node *n = mknode(val);
        if (n->gen) {
            if (!parseopts.dupbuildwarn)
                fatal("multiple rules generate '%s'", n->path->s);
            warn("multiple rules generate '%s'", n->path->s);
            --e->nout;
            if (i < e->outimpidx)
                --e->outimpidx;
        } else {
            n->gen = e;
            e->out[i] = n;
            ++i;
        }
    }
    e->in = e->nin ? xreallocarray(nullptr, e->nin, sizeof(e->in[0])) : nullptr;
    for (size_t i = 0; i < e->nin; ++i, ++path) {
        struct string *val = enveval(e->env, *path);
        canonpath(val);
        struct node *n = mknode(val);
        e->in[i] = n;
        nodeuse(n, e);
    }
    npaths = 0;

    struct string *val = edgevar(e, "pool", true);
    if (val)
        e->pool = poolget(val->s);
}

static void parseinclude(struct scanner *s, struct environment *env,
                         bool newscope) {
    struct evalstring *str = scanstring(s, true);
    if (!str)
        scanerror(s, "expected include path");
    scannewline(s);
    struct string *path = enveval(env, str);

    if (newscope)
        env = mkenv(env);
    parse(path->s, env);
    free(path);
}

static void parsedefault(struct scanner *s, struct environment *env) {
    scanpaths(s);
    deftarg = xreallocarray(deftarg, ndeftarg + npaths, sizeof(*deftarg));
    for (size_t i = 0; i < npaths; ++i) {
        struct string *path = enveval(env, paths[i]);
        canonpath(path);
        struct node *n = nodeget(path->s, path->n);
        if (!n)
            fatal("unknown target '%s'", path->s);
        free(path);
        deftarg[ndeftarg++] = n;
    }
    scannewline(s);
    npaths = 0;
}

static void parsepool(struct scanner *s, struct environment *env) {
    struct pool *p = mkpool(scanname(s));
    scannewline(s);
    while (scanindent(s)) {
        char *var = scanname(s);
        struct evalstring *val = nullptr;
        parselet(s, &val);
        if (strcmp(var, "depth") == 0) {
            struct string *str = enveval(env, val);
            char *end = nullptr;
            long depth = strtol(str->s, &end, 10);
            if (*end || depth <= 0)
                fatal("invalid pool depth '%s'", str->s);
            p->maxjobs = (int)depth;
            free(str);
        } else {
            fatal("unexpected pool variable '%s'", var);
        }
        free(var);
    }
    if (!p->maxjobs)
        fatal("pool '%s' has no depth", p->name);
}

static void checkversion(const char *ver) {
    char *end = nullptr;
    long major = strtol(ver, &end, 10);
    if (end == ver)
        fatal("invalid ninja_required_version");
    long minor = 0;
    if (*end == '.') {
        const char *mstart = end + 1;
        minor = strtol(mstart, &end, 10);
        if (end == mstart)
            fatal("invalid ninja_required_version");
    }
    if (major > NINJA_MAJOR || (major == NINJA_MAJOR && minor > NINJA_MINOR))
        fatal("ninja_required_version %s is newer than %d.%d", ver, NINJA_MAJOR,
              NINJA_MINOR);
}

void parse(const char *name, struct environment *env) {
    struct scanner s = {};
    char *var = nullptr;

    scaninit(&s, name);
    for (;;) {
        switch (scankeyword(&s, &var)) {
        case RULE:
            parserule(&s, env);
            break;
        case BUILD:
            parseedge(&s, env);
            break;
        case INCLUDE:
            parseinclude(&s, env, false);
            break;
        case SUBNINJA:
            parseinclude(&s, env, true);
            break;
        case DEFAULT:
            parsedefault(&s, env);
            break;
        case POOL:
            parsepool(&s, env);
            break;
        case VARIABLE: {
            struct evalstring *str = nullptr;
            parselet(&s, &str);
            struct string *val = enveval(env, str);
            if (strcmp(var, "ninja_required_version") == 0)
                checkversion(val->s);
            envaddvar(env, var, val);
            break;
        }
        case EOF:
            scanclose(&s);
            return;
        }
    }
}

void defaultnodes(void fn(struct node *)) {
    if (ndeftarg > 0) {
        for (size_t i = 0; i < ndeftarg; ++i)
            fn(deftarg[i]);
    } else {
        for (struct edge *e = alledges; e; e = e->allnext) {
            for (size_t i = 0; i < e->nout; ++i) {
                struct node *n = e->out[i];
                if (n->nuse == 0)
                    fn(n);
            }
        }
    }
}
