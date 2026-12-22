/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_HTAB_H
#define SAMU_HTAB_H

#include <stddef.h>
#include <stdint.h>

struct hashtable;

struct hashtablekey {
    uint64_t hash;
    const char *str;
    size_t len;
};

void htabkey(struct hashtablekey *, const char *, size_t);

struct hashtable *mkhtab(size_t);
void delhtab(struct hashtable *, void(void *));
void **htabput(struct hashtable *, struct hashtablekey *);
void *htabget(struct hashtable *, struct hashtablekey *);

uint64_t rapidhashv1(const void *, size_t);

#endif /* SAMU_HTAB_H */
