/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "build.h"
#include "deps.h"
#include "env.h"
#include "graph.h"
#include "os.h"
#include "util.h"

/*
 * .ninja_deps file format
 *
 * Header: "# ninjadeps\n" followed by a 4-byte format version in host byte
 * order, then binary records (32-bit length/type header + payload).
 * On z/OS this file is opened in binary mode and tagged binary so automatic
 * conversion never alters the binary records.
 */

static constexpr uint32_t MAX_RECORD_SIZE = 1u << 19;

struct nodearray {
    struct node **node;
    size_t len;
};

struct entry {
    struct node *node;
    struct nodearray deps;
    int64_t mtime;
};

static const char depsname[] = ".ninja_deps";
static const char depstmpname[] = ".ninja_deps.tmp";
static const char depsheader[] = "# ninjadeps\n";
static constexpr uint32_t DEPS_VER = 4;
static FILE *depsfile;
static struct entry *entries;
static size_t entrieslen, entriescap;

static void depswrite(const void *p, size_t n, size_t m) {
    if (fwrite(p, n, m, depsfile) != m)
        fatal("deps log write:");
}

static bool recordid(struct node *n) {
    if (n->id != -1)
        return false;
    if (entrieslen == (size_t)INT32_MAX)
        fatal("too many nodes");
    n->id = (int32_t)entrieslen++;
    size_t sz_wide = (n->path->n + 7u) & ~(size_t)3u;
    if (sz_wide + 4u >= MAX_RECORD_SIZE)
        fatal("ID record too large");
    uint32_t sz = (uint32_t)sz_wide;
    depswrite(&sz, 4, 1);
    depswrite(n->path->s, 1, n->path->n);
    static const char pad[4] = {};
    depswrite(pad, 1, (size_t)sz - n->path->n - 4u);
    uint32_t chk = ~(uint32_t)n->id;
    depswrite(&chk, 4, 1);

    return true;
}

static void recorddeps(struct node *out, const struct nodearray *deps,
                       int64_t mtime) {
    size_t sz_wide = 12u + deps->len * 4u;
    if (sz_wide + 4u >= MAX_RECORD_SIZE)
        fatal("deps record too large");
    uint32_t sz = (uint32_t)sz_wide | 0x8000'0000u;
    depswrite(&sz, 4, 1);
    uint32_t outid = (uint32_t)out->id;
    depswrite(&outid, 4, 1);
    uint64_t um = (uint64_t)mtime;
    uint32_t m = (uint32_t)(um & 0xffff'ffffu);
    depswrite(&m, 4, 1);
    m = (uint32_t)((um >> 32) & 0xffff'ffffu);
    depswrite(&m, 4, 1);
    for (size_t i = 0; i < deps->len; ++i) {
        uint32_t depid = (uint32_t)deps->node[i]->id;
        depswrite(&depid, 4, 1);
    }
}

void depsinit(const char *builddir) {
    char *depspath = nullptr;
    char *depstmppath = nullptr;
    const char *dp = depsname;
    const char *dtp = depstmpname;
    uint32_t cap = BUFSIZ;
    uint32_t ver = 0;
    uint32_t sz = 0;
    size_t nrecord = 0;

    if (depsfile)
        fclose(depsfile);
    entrieslen = 0;
    uint32_t *buf = xmalloc(cap);
    if (builddir) {
        xasprintf(&depspath, "%s/%s", builddir, depsname);
        dp = depspath;
    }
    depsfile = fopen(dp, "r+b");
    if (!depsfile) {
        if (errno != ENOENT)
            fatal("open %s:", dp);
        goto rewrite;
    }
    osfiletag_binary(fileno(depsfile));
    if (!fgets((char *)buf, (int)sizeof(depsheader), depsfile))
        goto rewrite;
    if (strcmp((char *)buf, depsheader) != 0) {
        warn("invalid deps log header");
        goto rewrite;
    }
    if (fread(&ver, sizeof(ver), 1, depsfile) != 1) {
        warn(ferror(depsfile) ? "deps log read:" : "deps log truncated");
        goto rewrite;
    }
    if (ver != DEPS_VER) {
        warn("unknown deps log version");
        goto rewrite;
    }
    for (nrecord = 0;; ++nrecord) {
        if (fread(&sz, sizeof(sz), 1, depsfile) != 1)
            break;
        bool isdep = (sz & 0x8000'0000u) != 0;
        sz &= 0x7fff'ffffu;
        if (sz > MAX_RECORD_SIZE) {
            warn("deps record too large");
            goto rewrite;
        }
        if (sz > cap) {
            do {
                cap *= 2u;
            } while (sz > cap);
            free(buf);
            buf = xmalloc(cap);
        }
        if (fread(buf, sz, 1, depsfile) != 1) {
            warn(ferror(depsfile) ? "deps log read:" : "deps log truncated");
            goto rewrite;
        }
        if (sz % 4u) {
            warn("invalid size, must be multiple of 4: %" PRIu32, sz);
            goto rewrite;
        }
        if (isdep) {
            if (sz < 12u) {
                warn("invalid size, must be at least 12: %" PRIu32, sz);
                goto rewrite;
            }
            sz -= 12u;
            uint32_t id = buf[0];
            if ((size_t)id >= entrieslen) {
                warn("invalid node ID: %" PRIu32, id);
                goto rewrite;
            }
            struct entry *entry = &entries[id];
            entry->mtime = (int64_t)(((uint64_t)buf[2] << 32) | buf[1]);
            struct edge *e = entry->node->gen;
            if (!e || !edgevar(e, "deps", true))
                continue;
            sz /= 4u;
            free(entry->deps.node);
            entry->deps.len = sz;
            entry->deps.node =
                sz ? xreallocarray(nullptr, sz, sizeof(struct node *))
                   : nullptr;
            for (size_t i = 0; i < sz; ++i) {
                id = buf[3 + i];
                if ((size_t)id >= entrieslen) {
                    warn("invalid node ID: %" PRIu32, id);
                    goto rewrite;
                }
                entry->deps.node[i] = entries[id].node;
            }
        } else {
            if (sz <= 4u) {
                warn("invalid size, must be greater than 4: %" PRIu32, sz);
                goto rewrite;
            }
            if ((uint32_t)entrieslen != ~buf[sz / 4u - 1u]) {
                warn("corrupt deps log, bad checksum");
                goto rewrite;
            }
            if (entrieslen == (size_t)INT32_MAX) {
                warn("too many nodes in deps log");
                goto rewrite;
            }
            size_t len = (size_t)sz - 4u;
            while (len > 0 && ((char *)buf)[len - 1] == '\0')
                --len;
            struct string *path = mkstr(len);
            memcpy(path->s, buf, len);
            path->s[len] = '\0';

            struct node *n = mknode(path);
            if (entrieslen >= entriescap) {
                entriescap = entriescap ? entriescap * 2 : 1024;
                entries =
                    xreallocarray(entries, entriescap, sizeof(entries[0]));
            }
            n->id = (int32_t)entrieslen;
            entries[entrieslen++] = (struct entry){.node = n};
        }
    }
    if (ferror(depsfile)) {
        warn("deps log read:");
        goto rewrite;
    }
    if (nrecord <= 1000 || nrecord < 3 * entrieslen) {
        free(depspath);
        free(buf);
        return;
    }

rewrite:
    free(buf);
    if (depsfile)
        fclose(depsfile);
    if (builddir) {
        xasprintf(&depstmppath, "%s/%s", builddir, depstmpname);
        dtp = depstmppath;
    }
    depsfile = fopen(dtp, "wb");
    if (!depsfile)
        fatal("open %s:", dtp);
    osfiletag_binary(fileno(depsfile));
    depswrite(depsheader, 1, sizeof(depsheader) - 1);
    uint32_t ver_out = DEPS_VER;
    depswrite(&ver_out, 1, sizeof(ver_out));

    for (size_t i = 0; i < entrieslen; ++i)
        entries[i].node->id = -1;
    struct entry *oldentries =
        entrieslen ? xreallocarray(nullptr, entrieslen, sizeof(entries[0]))
                   : nullptr;
    if (entrieslen > 0)
        memcpy(oldentries, entries, entrieslen * sizeof(entries[0]));

    size_t len = entrieslen;
    entrieslen = 0;
    for (size_t i = 0; i < len; ++i) {
        struct entry *entry = &oldentries[i];
        if (!entry->deps.len)
            continue;
        recordid(entry->node);
        if (entry->node->id >= 0 && (size_t)entry->node->id < entriescap)
            entries[entry->node->id] = *entry;
        for (size_t j = 0; j < entry->deps.len; ++j)
            recordid(entry->deps.node[j]);
        recorddeps(entry->node, &entry->deps, entry->mtime);
    }
    free(oldentries);
    fflush(depsfile);
    if (ferror(depsfile))
        fatal("deps log write failed");
    if (rename(dtp, dp) < 0)
        fatal("deps log rename:");
    free(depstmppath);
    free(depspath);
}

void depsclose(void) {
    if (!depsfile)
        return;
    fflush(depsfile);
    if (ferror(depsfile))
        fatal("deps log write failed");
    fclose(depsfile);
    depsfile = nullptr;
}

static bool isdepchar(int c) {
    if (c < 0 || c > 255)
        return false;
    // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound): bounded 0..255
    return isalnum((unsigned char)c) || strchr("$+,-./@\\_", c) != nullptr;
}

static struct nodearray *depsparse(const char *name, bool allowmissing) {
    static struct buffer buf;
    static struct nodearray deps;
    static size_t depscap;
    struct string *out = nullptr;

    deps.len = 0;
    FILE *f = fopen(name, "r");
    if (!f) {
        if (errno == ENOENT && allowmissing)
            return &deps;
        return nullptr;
    }
    osfileopen_text(fileno(f));
    bool sawcolon = false;
    buf.len = 0;
    int c = getc(f);
    for (;;) {
        while (isdepchar(c)) {
            switch (c) {
            case '\\': {
                int n = 0;
                do {
                    c = getc(f);
                    if (++n % 2 == 0)
                        bufadd(&buf, '\\');
                } while (c == '\\');
                if ((c == ' ' || c == '\t') && n % 2 != 0)
                    break;
                for (; n > 2; n -= 2)
                    bufadd(&buf, '\\');
                switch (c) {
                case '#':
                    break;
                case '\n':
                    c = ' ';
                    continue;
                default:
                    bufadd(&buf, '\\');
                    continue;
                }
                break;
            }
            case '$':
                c = getc(f);
                if (c != '$') {
                    warn("bad depfile '%s': contains variable reference", name);
                    goto err;
                }
                break;
            default:
                break;
            }
            bufadd(&buf, (char)c);
            c = getc(f);
        }
        if (sawcolon) {
            if (c != EOF && !isspace((unsigned char)c)) {
                warn("bad depfile '%s': '%c' is not a valid target character",
                     name, c);
                goto err;
            }
            if (buf.len > 0) {
                if (deps.len == depscap) {
                    depscap = deps.node ? depscap * 2 : 32;
                    deps.node =
                        xreallocarray(deps.node, depscap, sizeof(deps.node[0]));
                }
                struct string *in = mkstr(buf.len);
                memcpy(in->s, buf.data, buf.len);
                in->s[buf.len] = '\0';
                deps.node[deps.len++] = mknode(in);
            }
            if (c == '\n') {
                sawcolon = false;
                do {
                    c = getc(f);
                } while (c == '\n');
            }
            if (c == EOF)
                break;
        } else {
            while (c != EOF && isblank((unsigned char)c))
                c = getc(f);
            if (c == EOF)
                break;
            if (c != ':') {
                warn("bad depfile '%s': expected ':', saw '%c'", name, c);
                goto err;
            }
            if (!out) {
                out = mkstr(buf.len);
                memcpy(out->s, buf.data, buf.len);
                out->s[buf.len] = '\0';
            } else if (out->n != buf.len ||
                       memcmp(buf.data, out->s, buf.len) != 0) {
                warn("bad depfile '%s': multiple outputs: %.*s != %s", name,
                     (int)buf.len, buf.data, out->s);
                goto err;
            }
            sawcolon = true;
            c = getc(f);
        }
        buf.len = 0;
        for (;;) {
            if (c == '\\') {
                if (getc(f) != '\n') {
                    warn("bad depfile '%s': '\\' only allowed before newline",
                         name);
                    goto err;
                }
            } else if (c == EOF || !isblank((unsigned char)c)) {
                break;
            }
            c = getc(f);
        }
    }
    if (ferror(f)) {
        warn("depfile read '%s':", name);
        goto err;
    }
    free(out);
    fclose(f);
    return &deps;

err:
    free(out);
    fclose(f);
    return nullptr;
}

void depsload(struct edge *e) {
    struct nodearray *deps = nullptr;

    if (e->flags & FLAG_DEPS)
        return;
    e->flags |= FLAG_DEPS;
    struct node *n = e->out[0];
    struct string *deptype = edgevar(e, "deps", true);
    if (deptype) {
        if (n->id != -1 && n->mtime <= entries[n->id].mtime)
            deps = &entries[n->id].deps;
        else if (buildopts.explain)
            warn("explain %s: missing or outdated record in .ninja_deps",
                 n->path->s);
    } else {
        struct string *depfile = edgevar(e, "depfile", false);
        if (!depfile)
            return;
        deps = depsparse(depfile->s, false);
        if (buildopts.explain && !deps)
            warn("explain %s: missing or invalid depfile", n->path->s);
    }
    if (deps) {
        edgeadddeps(e, deps->node, deps->len);
    } else {
        n->dirty = true;
        e->flags |= FLAG_DIRTY_OUT;
    }
}

void depsrecord(struct edge *e) {
    struct string *deptype = edgevar(e, "deps", true);
    if (!deptype || deptype->n == 0)
        return;
    if (strcmp(deptype->s, "gcc") != 0) {
        warn("unsupported deps type: %s", deptype->s);
        return;
    }
    struct string *depfile = edgevar(e, "depfile", false);
    if (!depfile || depfile->n == 0) {
        warn("deps but no depfile");
        return;
    }
    struct node *out = e->out[0];
    struct nodearray *deps = depsparse(depfile->s, true);
    if (!buildopts.keepdepfile)
        remove(depfile->s);
    if (!deps)
        return;
    bool update = false;
    if (recordid(out)) {
        update = true;
    } else {
        struct entry *entry = &entries[out->id];
        if (entry->mtime != out->mtime || entry->deps.len != deps->len)
            update = true;
        for (size_t i = 0; i < deps->len && !update; ++i) {
            if (entry->deps.node[i] != deps->node[i])
                update = true;
        }
    }
    for (size_t i = 0; i < deps->len; ++i) {
        if (recordid(deps->node[i]))
            update = true;
    }
    if (update) {
        recorddeps(out, deps, out->mtime);
        if (fflush(depsfile) < 0)
            fatal("deps log flush:");
    }
}
