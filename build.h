/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_BUILD_H
#define SAMU_BUILD_H

#include <stddef.h>

struct node;

struct buildoptions {
    size_t maxjobs, maxfail;
    bool verbose, explain, keepdepfile, keeprsp, dryrun;
    const char *statusfmt;
    double maxload;
};

extern struct buildoptions buildopts;

/* reset state, so a new build can be executed */
void buildreset(void);
/* schedule a particular target to be built */
void buildadd(struct node *);
/* execute rules to build the scheduled targets */
void build(void);

#endif /* SAMU_BUILD_H */
