/* Modified for z/OS C23 fork; see LICENSE for copyright details. */
#ifndef SAMU_DEPS_H
#define SAMU_DEPS_H

struct edge;

void depsinit(const char *);
void depsclose(void);
void depsload(struct edge *);
void depsrecord(struct edge *);

#endif /* SAMU_DEPS_H */
