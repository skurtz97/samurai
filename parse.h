/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_PARSE_H
#define SAMU_PARSE_H

struct environment;
struct node;

struct parseoptions {
    bool dupbuildwarn;
};

void parseinit(void);
void parse(const char *, struct environment *);

extern struct parseoptions parseopts;

/* supported ninja version */
enum : int {
    NINJA_MAJOR = 1,
    NINJA_MINOR = 9,
};

/* execute a function with all default nodes */
void defaultnodes(void(struct node *));

#endif /* SAMU_PARSE_H */
