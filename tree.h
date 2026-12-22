/* Modified 2026 by Sean Kurtz for C23 and z/OS; see LICENSE for copyright
 * details. */
#ifndef SAMU_TREE_H
#define SAMU_TREE_H

/* binary tree node, sorted lexicographically for fast lookup */
struct treenode {
    char *key;
    void *value;
    struct treenode *child[2];
    int height;
};

/* free a tree and its children recursively, free keys and values with a
 * function */
void deltree(struct treenode *, void(void *), void(void *));
/* search a binary tree for a key, return the node or nullptr */
struct treenode *treefind(struct treenode *, const char *);
/* insert into a binary tree a key and a value, replace and return the old
 * value if the key already exists */
void *treeinsert(struct treenode **, char *, void *);

#endif /* SAMU_TREE_H */
