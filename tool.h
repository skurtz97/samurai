/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_TOOL_H
#define SAMU_TOOL_H

struct tool {
    const char *name;
    int (*run)(int, char *[]);
};

const struct tool *toolget(const char *);

#endif /* SAMU_TOOL_H */
