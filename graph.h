/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_GRAPH_H
#define SAMU_GRAPH_H

#include <stddef.h>
#include <stdint.h>

/* special mtime values */
enum : int64_t {
    /* we haven't stat the file yet */
    MTIME_UNKNOWN = -1,
    /* the file does not exist */
    MTIME_MISSING = -2,
};

enum : unsigned {
    FLAG_WORK = 1u << 0,      /* scheduled for build */
    FLAG_HASH = 1u << 1,      /* calculated the command hash */
    FLAG_DIRTY_IN = 1u << 3,  /* dirty input */
    FLAG_DIRTY_OUT = 1u << 4, /* missing or outdated output */
    FLAG_DIRTY = FLAG_DIRTY_IN | FLAG_DIRTY_OUT,
    FLAG_CYCLE = 1u << 5, /* used for cycle detection */
    FLAG_DEPS = 1u << 6,  /* dependencies loaded */
};

struct node {
    /* shellpath is the escaped shell path, populated as needed by nodepath */
    struct string *path, *shellpath;

    /* modification time of file (in nanoseconds) and build log entry */
    int64_t mtime, logmtime;

    /* generating edge and dependent edges */
    struct edge *gen, **use;
    size_t nuse;

    /* command hash used to build this output, read from build log */
    uint64_t hash;

    /* ID for .ninja_deps. -1 if not present in log. */
    int32_t id;

    /* does the node need to be rebuilt */
    bool dirty;
};

/* build rule, i.e., edge between inputs and outputs */
struct edge {
    struct rule *rule;
    struct pool *pool;
    struct environment *env;

    /* input and output nodes */
    struct node **out, **in;
    size_t nout, nin;

    /* index of first implicit output */
    size_t outimpidx;
    /* index of first implicit and order-only input */
    size_t inimpidx, inorderidx;

    /* command hash */
    uint64_t hash;

    /* how many inputs need to be rebuilt or pruned before this edge is ready */
    size_t nblock;
    /* how many inputs need to be pruned before all outputs can be pruned */
    size_t nprune;

    unsigned flags;

    /* used to coordinate ready work in build() */
    struct edge *worknext;
    /* used for alledges linked list */
    struct edge *allnext;
};

void graphinit(void);

/* create a new node or return existing node */
struct node *mknode(struct string *);
/* lookup a node by name; returns nullptr if it does not exist */
struct node *nodeget(const char *, size_t);
/* update the mtime field of a node */
void nodestat(struct node *);
/* get a node's path, possibly escaped for the shell */
struct string *nodepath(struct node *, bool);
/* record the usage of a node by an edge */
void nodeuse(struct node *, struct edge *);

/* create a new edge with the given parent environment */
struct edge *mkedge(struct environment *parent);
/* compute the rapidhashv1 of an edge command and store it in the hash field */
void edgehash(struct edge *);
/* add dependencies from $depfile or .ninja_deps as implicit inputs */
void edgeadddeps(struct edge *e, struct node **deps, size_t ndeps);

/* a single linked list of all edges, valid up until build() */
extern struct edge *alledges;

#endif /* SAMU_GRAPH_H */
