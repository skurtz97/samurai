/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_UTIL_H
#define SAMU_UTIL_H

#include <stddef.h>
#if !defined(__MVS__) && __has_include(<stdckdint.h>)
#include <stdckdint.h>
#else
#define ckd_add(res, a, b) __builtin_add_overflow((a), (b), (res))
#define ckd_sub(res, a, b) __builtin_sub_overflow((a), (b), (res))
#define ckd_mul(res, a, b) __builtin_mul_overflow((a), (b), (res))
#endif

#if defined(__GNUC__) || defined(__clang__)
#define PRINTFLIKE(f, a) __attribute__((format(printf, f, a)))
#else
#define PRINTFLIKE(f, a)
#endif

struct buffer {
    char *data;
    size_t len, cap;
};

struct string {
    size_t n;
    char s[];
};

/* an unevaluated string */
struct evalstring {
    char *var;
    struct string *str;
    struct evalstring *next;
};

#ifndef COUNTOF
#define COUNTOF(a) (sizeof(a) / sizeof((a)[0]))
#endif

void warn(const char *, ...) PRINTFLIKE(1, 2);
[[noreturn]] void fatal(const char *, ...) PRINTFLIKE(1, 2);

[[nodiscard]] void *xmalloc(size_t);
[[nodiscard]] void *xreallocarray(void *, size_t, size_t);
[[nodiscard]] char *xmemdup(const char *, size_t);
int xasprintf(char **, const char *, ...) PRINTFLIKE(2, 3);

/* append a byte to a buffer */
void bufadd(struct buffer *buf, char c);

/* allocates a new string with length n. n + 1 bytes are allocated for
 * s, but not initialized. */
[[nodiscard]] struct string *mkstr(size_t n);

/* delete an unevaluated string */
void delevalstr(void *);

/* canonicalizes the given path by removing duplicate slashes, and
 * folding '/.' and 'foo/..' */
void canonpath(struct string *);

/* write a new file with the given name and contents */
int writefile(const char *, struct string *);

#endif /* SAMU_UTIL_H */
