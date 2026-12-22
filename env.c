/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#include <stdlib.h>
#include <string.h>
#include "env.h"
#include "graph.h"
#include "tree.h"
#include "util.h"

struct environment {
    struct environment *parent;
    struct treenode *bindings;
    struct treenode *rules;
    struct environment *allnext;
};

struct environment *rootenv;
struct rule phonyrule = {.name = "phony"};
struct pool consolepool = {.name = "console", .maxjobs = 1};
static struct treenode *pools;
static struct environment *allenvs;

static void addpool(struct pool *);
static void delpool(void *);
static void delrule(void *);

void envinit(void) {
    while (allenvs) {
        struct environment *env = allenvs;
        allenvs = env->allnext;
        deltree(env->bindings, free, free);
        deltree(env->rules, nullptr, delrule);
        free(env);
    }
    deltree(pools, nullptr, delpool);

    rootenv = mkenv(nullptr);
    envaddrule(rootenv, &phonyrule);
    pools = nullptr;
    addpool(&consolepool);
}

static void addvar(struct treenode **tree, char *var, void *val) {
    void *old = treeinsert(tree, var, val);
    if (old)
        free(old);
}

struct environment *mkenv(struct environment *parent) {
    struct environment *env = xmalloc(sizeof(*env));
    env->parent = parent;
    env->bindings = nullptr;
    env->rules = nullptr;
    env->allnext = allenvs;
    allenvs = env;

    return env;
}

struct string *envvar(struct environment *env, const char *var) {
    do {
        struct treenode *n = treefind(env->bindings, var);
        if (n)
            return n->value;
        env = env->parent;
    } while (env);

    return nullptr;
}

void envaddvar(struct environment *env, char *var, struct string *val) {
    addvar(&env->bindings, var, val);
}

static struct string *merge(struct evalstring *str, size_t n) {
    struct string *result = mkstr(n);
    char *s = result->s;
    for (struct evalstring *p = str; p; p = p->next) {
        if (!p->str)
            continue;
        memcpy(s, p->str->s, p->str->n);
        s += p->str->n;
    }
    *s = '\0';

    return result;
}

struct string *enveval(struct environment *env, struct evalstring *str) {
    size_t n = 0;
    for (struct evalstring *p = str; p; p = p->next) {
        if (p->var)
            p->str = envvar(env, p->var);
        if (p->str && ckd_add(&n, n, p->str->n))
            fatal("evaluated string too large");
    }
    struct string *res = merge(str, n);
    delevalstr(str);

    return res;
}

void envaddrule(struct environment *env, struct rule *r) {
    if (treeinsert(&env->rules, r->name, r))
        fatal("rule '%s' redefined", r->name);
}

struct rule *envrule(struct environment *env, const char *name) {
    do {
        struct treenode *n = treefind(env->rules, name);
        if (n)
            return n->value;
        env = env->parent;
    } while (env);

    return nullptr;
}

static struct string *pathlist(struct node **nodes, size_t n, char sep,
                               bool escape) {
    if (n == 0)
        return nullptr;
    if (n == 1)
        return nodepath(nodes[0], escape);
    size_t len = 0;
    for (size_t i = 0; i < n; ++i) {
        if (ckd_add(&len, len, nodepath(nodes[i], escape)->n))
            fatal("path list too large");
    }
    size_t total;
    if (ckd_add(&total, len, n - 1))
        fatal("path list too large");
    struct string *result = mkstr(total);
    char *s = result->s;
    for (size_t i = 0; i < n; ++i) {
        struct string *path = nodepath(nodes[i], escape);
        memcpy(s, path->s, path->n);
        s += path->n;
        *s++ = sep;
    }
    *--s = '\0';

    return result;
}

struct rule *mkrule(char *name) {
    struct rule *r = xmalloc(sizeof(*r));
    r->name = name;
    r->bindings = nullptr;

    return r;
}

static void delrule(void *ptr) {
    struct rule *r = ptr;

    if (r == &phonyrule)
        return;
    deltree(r->bindings, free, delevalstr);
    free(r->name);
    free(r);
}

void ruleaddvar(struct rule *r, char *var, struct evalstring *val) {
    addvar(&r->bindings, var, val);
}

struct string *edgevar(struct edge *e, const char *var, bool escape) {
    static char cycle_marker;
    void *const cycle = &cycle_marker;

    if (strcmp(var, "in") == 0)
        return pathlist(e->in, e->inimpidx, ' ', escape);
    if (strcmp(var, "in_newline") == 0)
        return pathlist(e->in, e->inimpidx, '\n', escape);
    if (strcmp(var, "out") == 0)
        return pathlist(e->out, e->outimpidx, ' ', escape);
    struct treenode *n = treefind(e->env->bindings, var);
    if (n)
        return n->value;
    n = treefind(e->rule->bindings, var);
    if (!n)
        return envvar(e->env->parent, var);
    if (n->value == cycle)
        fatal("cycle in rule variable involving '%s'", var);
    struct evalstring *str = n->value;
    n->value = cycle;
    size_t len = 0;
    for (struct evalstring *p = str; p; p = p->next) {
        if (p->var)
            p->str = edgevar(e, p->var, escape);
        if (p->str && ckd_add(&len, len, p->str->n))
            fatal("evaluated variable too large");
    }
    n->value = str;
    return merge(str, len);
}

static void addpool(struct pool *p) {
    if (treeinsert(&pools, p->name, p))
        fatal("pool '%s' redefined", p->name);
}

struct pool *mkpool(char *name) {
    struct pool *p = xmalloc(sizeof(*p));
    p->name = name;
    p->numjobs = 0;
    p->maxjobs = 0;
    p->work = nullptr;
    addpool(p);

    return p;
}

static void delpool(void *ptr) {
    struct pool *p = ptr;

    if (p == &consolepool)
        return;
    free(p->name);
    free(p);
}

struct pool *poolget(const char *name) {
    struct treenode *n = treefind(pools, name);
    if (!n)
        fatal("unknown pool '%s'", name);

    return n->value;
}
