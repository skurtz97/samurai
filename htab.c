/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "htab.h"
#include "util.h"

struct hashtable {
    size_t len, cap;
    struct hashtablekey *keys;
    void **vals;
};

void htabkey(struct hashtablekey *k, const char *s, size_t n) {
    k->str = s;
    k->len = n;
    k->hash = rapidhashv1(s, n);
}

struct hashtable *mkhtab(size_t cap) {
    assert(cap > 0 && !(cap & (cap - 1)));
    struct hashtable *h = xmalloc(sizeof(*h));
    h->len = 0;
    h->cap = cap;
    h->keys = xreallocarray(nullptr, cap, sizeof(h->keys[0]));
    h->vals = xreallocarray(nullptr, cap, sizeof(h->vals[0]));
    for (size_t i = 0; i < cap; ++i)
        h->keys[i].str = nullptr;

    return h;
}

void delhtab(struct hashtable *h, void del(void *)) {
    if (!h)
        return;
    if (del) {
        for (size_t i = 0; i < h->cap; ++i) {
            if (h->keys[i].str)
                del(h->vals[i]);
        }
    }
    free(h->keys);
    free(h->vals);
    free(h);
}

static bool keyequal(const struct hashtablekey *k1,
                     const struct hashtablekey *k2) {
    if (k1->hash != k2->hash || k1->len != k2->len)
        return false;
    return memcmp(k1->str, k2->str, k1->len) == 0;
}

static size_t keyindex(const struct hashtable *h,
                       const struct hashtablekey *k) {
    size_t i = (size_t)(k->hash & (h->cap - 1));
    while (h->keys[i].str && !keyequal(&h->keys[i], k))
        i = (i + 1) & (h->cap - 1);
    return i;
}

void **htabput(struct hashtable *h, struct hashtablekey *k) {
    if (h->cap / 2 < h->len) {
        struct hashtablekey *oldkeys = h->keys;
        void **oldvals = h->vals;
        size_t oldcap = h->cap;
        if (ckd_mul(&h->cap, h->cap, (size_t)2))
            fatal("hashtable overflow");
        h->keys = xreallocarray(nullptr, h->cap, sizeof(h->keys[0]));
        h->vals = xreallocarray(nullptr, h->cap, sizeof(h->vals[0]));
        for (size_t i = 0; i < h->cap; ++i)
            h->keys[i].str = nullptr;
        for (size_t i = 0; i < oldcap; ++i) {
            if (oldkeys[i].str) {
                size_t j = keyindex(h, &oldkeys[i]);
                h->keys[j] = oldkeys[i];
                h->vals[j] = oldvals[i];
            }
        }
        free(oldkeys);
        free(oldvals);
    }
    size_t i = keyindex(h, k);
    if (!h->keys[i].str) {
        h->keys[i] = *k;
        h->vals[i] = nullptr;
        ++h->len;
    }

    return &h->vals[i];
}

void *htabget(struct hashtable *h, struct hashtablekey *k) {
    size_t i = keyindex(h, k);
    return h->keys[i].str ? h->vals[i] : nullptr;
}

static inline uint_least32_t getle32(const void *p) {
    const unsigned char *b = p;
    uint_least32_t v = (uint_least32_t)b[0];
    v |= (uint_least32_t)b[1] << 8;
    v |= (uint_least32_t)b[2] << 16;
    v |= (uint_least32_t)b[3] << 24;
    return v;
}

static inline uint_least64_t getle64(const void *p) {
    const unsigned char *b = p;
    uint_least64_t v = (uint_least64_t)b[0];
    v |= (uint_least64_t)b[1] << 8;
    v |= (uint_least64_t)b[2] << 16;
    v |= (uint_least64_t)b[3] << 24;
    v |= (uint_least64_t)b[4] << 32;
    v |= (uint_least64_t)b[5] << 40;
    v |= (uint_least64_t)b[6] << 48;
    v |= (uint_least64_t)b[7] << 56;
    return v;
}

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L &&                \
    defined(BITINT_MAXWIDTH) && BITINT_MAXWIDTH >= 128
#define SAMU_UINT128 unsigned _BitInt(128)
#elifdef __SIZEOF_INT128__
#define SAMU_UINT128 __uint128_t
#endif

static inline void mum(uint64_t *a, uint64_t *b) {
#ifdef SAMU_UINT128
    SAMU_UINT128 r = *a;
    r *= *b;
    *a = (uint64_t)r;
    *b = (uint64_t)(r >> 64);
#else
    uint64_t al = (uint32_t)*a;
    uint64_t bl = (uint32_t)*b;
    uint64_t ah = *a >> 32;
    uint64_t bh = *b >> 32;
    uint64_t ll = al * bl;
    uint64_t lh = al * bh;
    uint64_t hl = ah * bl;
    uint64_t hh = ah * bh;

    uint64_t m = (ll >> 32) + lh + (hl & 0xffffffffu);
    uint64_t rl = (ll & 0xffffffffu) | (m << 32);
    uint64_t rh = hh + (m >> 32) + (hl >> 32);
    *a = rl;
    *b = rh;
#endif
}

static inline uint64_t mix(uint64_t a, uint64_t b) {
    mum(&a, &b);
    return a ^ b;
}

uint64_t rapidhashv1(const void *ptr, size_t len) {
    static constexpr uint64_t SECRET[3] = {
        0x2d358dccaa6c78a5ull,
        0x8bb84b93962eacc9ull,
        0x4b33a62ed433d4a3ull,
    };
    uint64_t seed[3];
    const unsigned char *pos = ptr;
    const unsigned char *end = pos + len;

    seed[0] = 0xbdd89aa982704029ull;
    seed[0] ^= mix(seed[0] ^ SECRET[0], SECRET[1]) ^ (uint64_t)len;
    if (len == 0) {
        seed[1] = seed[2] = 0;
    } else if (len < 4) {
        seed[1] = ((uint64_t)pos[0] << 56) | ((uint64_t)pos[len > 1] << 32) |
                  (uint64_t)end[-1];
        seed[2] = 0;
    } else if (len <= 16) {
        seed[1] = ((uint64_t)getle32(pos) << 32) | getle32(end - 4);
        if (len >= 8) {
            pos += 4;
            end -= 4;
        }
        seed[2] = ((uint64_t)getle32(pos) << 32) | getle32(end - 4);
    } else {
        seed[1] = seed[2] = seed[0];
        if (len > 48) {
            do {
                for (int i = 0; i < 3; ++i, pos += 16) {
                    seed[i] = mix(getle64(pos) ^ SECRET[i],
                                  getle64(pos + 8) ^ seed[i]);
                }
            } while (end - pos >= 48);
            seed[0] ^= seed[1] ^ seed[2];
        }
        if (end - pos > 16) {
            seed[0] ^= SECRET[1];
            do {
                seed[0] =
                    mix(getle64(pos) ^ SECRET[2], getle64(pos + 8) ^ seed[0]);
                pos += 16;
            } while (end - pos > 16);
        }
        seed[1] = getle64(end - 16);
        seed[2] = getle64(end - 8);
    }
    seed[1] ^= SECRET[1];
    seed[2] ^= seed[0];
    mum(&seed[1], &seed[2]);
    return mix(seed[1] ^ SECRET[0] ^ (uint64_t)len, seed[2] ^ SECRET[1]);
}
