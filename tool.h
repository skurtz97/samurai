/* Modified for z/OS C23 fork; see LICENSE for copyright details. */
#ifndef SAMU_TOOL_H
#define SAMU_TOOL_H

struct tool {
    const char *name;
    int (*run)(int, char *[]);
};

const struct tool *toolget(const char *);

#endif /* SAMU_TOOL_H */
