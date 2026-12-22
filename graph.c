/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "env.h"
#include "graph.h"
#include "htab.h"
#include "os.h"
#include "util.h"

static struct hashtable *allnodes;
struct edge *alledges;

static void delnode(void *p) {
    struct node *n = p;

    if (n->shellpath != n->path)
        free(n->shellpath);
    free(n->use);
    free(n->path);
    free(n);
}

void graphinit(void) {
    delhtab(allnodes, delnode);
    while (alledges) {
        struct edge *e = alledges;
        alledges = e->allnext;
        free(e->out);
        free(e->in);
        free(e);
    }
    allnodes = mkhtab(1024);
}

struct node *mknode(struct string *path) {
    struct hashtablekey k;

    htabkey(&k, path->s, path->n);
    void **v = htabput(allnodes, &k);
    if (*v) {
        free(path);
        return *v;
    }
    struct node *n = xmalloc(sizeof(*n));
    n->path = path;
    n->shellpath = nullptr;
    n->gen = nullptr;
    n->use = nullptr;
    n->nuse = 0;
    n->mtime = MTIME_UNKNOWN;
    n->logmtime = MTIME_MISSING;
    n->hash = 0;
    n->id = -1;
    n->dirty = false;
    *v = n;

    return n;
}

struct node *nodeget(const char *path, size_t len) {
    struct hashtablekey k;

    if (!len)
        len = strlen(path);
    htabkey(&k, path, len);
    return htabget(allnodes, &k);
}

void nodestat(struct node *n) {
    n->mtime = osmtime(n->path->s);
}

struct string *nodepath(struct node *n, bool escape) {
    if (!escape)
        return n->path;
    if (n->shellpath)
        return n->shellpath;
    bool need_escape = false;
    size_t nquote = 0;
    for (const char *s = n->path->s; *s; ++s) {
        if (!isalnum((unsigned char)*s) && !strchr("_+-./", *s))
            need_escape = true;
        if (*s == '\'')
            ++nquote;
    }
    if (need_escape) {
        n->shellpath = mkstr(n->path->n + 2 + 3 * nquote);
        char *d = n->shellpath->s;
        *d++ = '\'';
        for (const char *s = n->path->s; *s; ++s) {
            *d++ = *s;
            if (*s == '\'') {
                *d++ = '\\';
                *d++ = '\'';
                *d++ = '\'';
            }
        }
        *d++ = '\'';
        *d = '\0';
    } else {
        n->shellpath = n->path;
    }
    return n->shellpath;
}

void nodeuse(struct node *n, struct edge *e) {
    if (!(n->nuse & (n->nuse - 1)))
        n->use = xreallocarray(n->use, n->nuse ? n->nuse * 2 : 1,
                               sizeof(struct edge *));
    n->use[n->nuse++] = e;
}

struct edge *mkedge(struct environment *parent) {
    struct edge *e = xmalloc(sizeof(*e));
    e->env = mkenv(parent);
    e->rule = nullptr;
    e->pool = nullptr;
    e->out = nullptr;
    e->nout = 0;
    e->in = nullptr;
    e->nin = 0;
    e->outimpidx = 0;
    e->inimpidx = 0;
    e->inorderidx = 0;
    e->hash = 0;
    e->nblock = 0;
    e->nprune = 0;
    e->flags = 0;
    e->worknext = nullptr;
    e->allnext = alledges;
    alledges = e;

    return e;
}

void edgehash(struct edge *e) {
    static const char sep[] = ";rspfile=";

    if (e->flags & FLAG_HASH)
        return;
    e->flags |= FLAG_HASH;
    struct string *cmd = edgevar(e, "command", true);
    if (!cmd)
        fatal("rule '%s' has no command", e->rule->name);
    struct string *rsp = edgevar(e, "rspfile_content", true);
    if (rsp && rsp->n > 0) {
        struct string *s = mkstr(cmd->n + sizeof(sep) - 1 + rsp->n);
        memcpy(s->s, cmd->s, cmd->n);
        memcpy(s->s + cmd->n, sep, sizeof(sep) - 1);
        memcpy(s->s + cmd->n + sizeof(sep) - 1, rsp->s, rsp->n);
        s->s[s->n] = '\0';
        e->hash = rapidhashv1(s->s, s->n);
        free(s);
    } else {
        e->hash = rapidhashv1(cmd->s, cmd->n);
    }
}

static struct edge *mkphony(struct node *n) {
    struct edge *e = mkedge(rootenv);
    e->rule = &phonyrule;
    e->inimpidx = 0;
    e->inorderidx = 0;
    e->outimpidx = 1;
    e->nout = 1;
    e->out = xmalloc(sizeof(struct node *));
    e->out[0] = n;

    return e;
}

void edgeadddeps(struct edge *e, struct node **deps, size_t ndeps) {
    for (size_t i = 0; i < ndeps; ++i) {
        struct node *n = deps[i];
        if (!n->gen)
            n->gen = mkphony(n);
        nodeuse(n, e);
    }
    e->in = xreallocarray(e->in, e->nin + ndeps, sizeof(e->in[0]));
    struct node **order = e->in + e->inorderidx;
    size_t norder = e->nin - e->inorderidx;
    if (norder > 0)
        memmove(order + ndeps, order, norder * sizeof(e->in[0]));
    if (ndeps > 0)
        memcpy(order, deps, ndeps * sizeof(e->in[0]));
    e->inorderidx += ndeps;
    e->nin += ndeps;
}
