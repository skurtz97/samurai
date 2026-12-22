/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_ENV_H
#define SAMU_ENV_H

struct edge;
struct environment;
struct evalstring;
struct string;
struct treenode;

struct rule {
    char *name;
    struct treenode *bindings;
};

struct pool {
    char *name;
    int numjobs, maxjobs;

    /* a queue of ready edges blocked by the pool's capacity */
    struct edge *work;
};

void envinit(void);

struct environment *mkenv(struct environment *);
struct string *envvar(struct environment *, const char *);
void envaddvar(struct environment *, char *, struct string *);
struct string *enveval(struct environment *, struct evalstring *);
struct rule *envrule(struct environment *, const char *);
void envaddrule(struct environment *, struct rule *);

struct rule *mkrule(char *);
void ruleaddvar(struct rule *, char *, struct evalstring *);

struct pool *mkpool(char *);
struct pool *poolget(const char *);

struct string *edgevar(struct edge *, const char *, bool);

extern struct environment *rootenv;
extern struct rule phonyrule;
extern struct pool consolepool;

#endif /* SAMU_ENV_H */
