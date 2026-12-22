/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "os.h"
#include "util.h"

extern const char *argv0;

static void vwarn(const char *fmt, va_list ap) {
    fprintf(stderr, "%s: ", argv0);
    vfprintf(stderr, fmt, ap);
    if (fmt[0] && fmt[strlen(fmt) - 1] == ':') {
        putc(' ', stderr);
        perror(nullptr);
    } else {
        putc('\n', stderr);
    }
}

void warn(const char *fmt, ...) {
    va_list ap;

    va_start(ap, fmt);
    vwarn(fmt, ap);
    va_end(ap);
}

[[noreturn]] void fatal(const char *fmt, ...) {
    va_list ap;

    va_start(ap, fmt);
    vwarn(fmt, ap);
    va_end(ap);
    exit(1);
}

void *xmalloc(size_t n) {
    void *p = malloc(n);
    if (!p)
        fatal("malloc:");

    return p;
}

static void *safe_reallocarray(void *p, size_t n, size_t m) {
    size_t total;
    if (ckd_mul(&total, n, m)) {
        errno = ENOMEM;
        return nullptr;
    }
    return realloc(p, total);
}

void *xreallocarray(void *p, size_t n, size_t m) {
    p = safe_reallocarray(p, n, m);
    if (!p && n != 0 && m != 0)
        fatal("reallocarray:");

    return p;
}

char *xmemdup(const char *s, size_t n) {
    char *p = xmalloc(n);
    memcpy(p, s, n);

    return p;
}

int xasprintf(char **s, const char *fmt, ...) {
    va_list ap;
    int ret;
    size_t n;

    va_start(ap, fmt);
    ret = vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    if (ret < 0)
        fatal("vsnprintf:");
    n = (size_t)ret + 1;
    *s = xmalloc(n);
    va_start(ap, fmt);
    ret = vsnprintf(*s, n, fmt, ap);
    va_end(ap);
    if (ret < 0 || (size_t)ret >= n)
        fatal("vsnprintf:");

    return ret;
}

void bufadd(struct buffer *buf, char c) {
    if (buf->len >= buf->cap) {
        size_t newcap;
        if (buf->cap == 0) {
            newcap = 256;
        } else if (ckd_mul(&newcap, buf->cap, (size_t)2)) {
            fatal("buffer overflow");
        }
        char *newdata = realloc(buf->data, newcap);
        if (!newdata)
            fatal("realloc:");
        buf->cap = newcap;
        buf->data = newdata;
    }
    buf->data[buf->len++] = c;
}

struct string *mkstr(size_t n) {
    size_t total;
    if (ckd_add(&total, sizeof(struct string), n) ||
        ckd_add(&total, total, (size_t)1))
        fatal("string too large");
    struct string *str = xmalloc(total);
    str->n = n;

    return str;
}

void delevalstr(void *ptr) {
    struct evalstring *str = ptr;
    struct evalstring *p;

    while (str) {
        p = str;
        str = str->next;
        if (p->var)
            free(p->var);
        else
            free(p->str);
        free(p);
    }
}

void canonpath(struct string *path) {
    char *component[60];
    size_t n;
    char *s, *d, *end;

    if (path->n == 0)
        fatal("empty path");
    s = d = path->s;
    end = path->s + path->n;
    n = 0;
    if (*s == '/') {
        ++s;
        ++d;
    }
    while (s < end) {
        switch (s[0]) {
        case '/':
            ++s;
            continue;
        case '.':
            switch (s[1]) {
            case '\0':
            case '/':
                s += 2;
                continue;
            case '.':
                if (s[2] != '/' && s[2] != '\0')
                    break;
                if (n > 0) {
                    d = component[--n];
                } else {
                    *d++ = s[0];
                    *d++ = s[1];
                    *d++ = s[2];
                }
                s += 3;
                continue;
            }
        }
        if (n == COUNTOF(component))
            fatal("path has too many components: %s", path->s);
        component[n++] = d;
        while (*s != '/' && *s != '\0')
            *d++ = *s++;
        *d++ = *s++;
    }
    if (d == path->s) {
        *d++ = '.';
        *d = '\0';
    } else {
        *--d = '\0';
    }
    path->n = (size_t)(d - path->s);
}

int writefile(const char *name, struct string *s) {
    FILE *f = fopen(name, "w");
    if (!f) {
        warn("open %s:", name);
        return -1;
    }
    osfiletag_text(fileno(f));
    int ret = 0;
    if (s && (fwrite(s->s, 1, s->n, f) != s->n || fflush(f) != 0)) {
        warn("write %s:", name);
        ret = -1;
    }
    fclose(f);

    return ret;
}
