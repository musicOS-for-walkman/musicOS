/* strpool.c - see strpool.h. */
#include "strpool.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define CHUNK_BYTES (64u * 1024u)

typedef struct Chunk {
    struct Chunk *next;
    size_t used;
    size_t cap;
} Chunk;

struct StrPool {
    Chunk *head;
    const char **slots;      /* open addressing, power-of-two capacity */
    size_t slot_cap;
    size_t slot_used;
};

StrPool *strpool_new(void) { return (StrPool *)calloc(1, sizeof(StrPool)); }

void strpool_free(StrPool *p) {
    if (!p) return;
    for (Chunk *c = p->head; c;) {
        Chunk *next = c->next;
        free(c);
        c = next;
    }
    free((void *)p->slots);
    free(p);
}

static void *take(StrPool *p, size_t n, size_t align) {
    if (!p) return NULL;
    Chunk *c = p->head;
    size_t at = c ? (c->used + align - 1) & ~(align - 1) : 0;
    if (!c || at > c->cap || n > c->cap - at) {
        size_t cap = n > CHUNK_BYTES ? n : CHUNK_BYTES;
        c = (Chunk *)malloc(sizeof(*c) + cap);
        if (!c) return NULL;
        c->next = p->head;
        c->cap = cap;
        p->head = c;
        at = 0;
    }
    c->used = at + n;
    return (char *)(c + 1) + at;
}

void *strpool_alloc(StrPool *p, size_t n) {
    void *m = take(p, n, sizeof(void *));
    if (m) memset(m, 0, n);
    return m;
}

const char *strpool_add(StrPool *p, const char *s) {
    if (!s || !s[0]) return "";
    size_t n = strlen(s) + 1;
    char *m = (char *)take(p, n, 1);
    if (!m) return "";
    memcpy(m, s, n);
    return m;
}

static uint32_t hash_str(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

static size_t find_slot(const StrPool *p, const char *s) {
    size_t i = hash_str(s) & (p->slot_cap - 1);
    while (p->slots[i] && strcmp(p->slots[i], s) != 0)
        i = (i + 1) & (p->slot_cap - 1);
    return i;
}

static void grow(StrPool *p) {
    size_t old_cap = p->slot_cap, cap = old_cap ? old_cap * 2 : 1024;
    const char **old = p->slots;
    const char **slots = (const char **)calloc(cap, sizeof(*slots));
    if (!slots) return;
    p->slots = slots;
    p->slot_cap = cap;
    for (size_t i = 0; i < old_cap; i++)
        if (old[i]) slots[find_slot(p, old[i])] = old[i];
    free((void *)old);
}

const char *strpool_intern(StrPool *p, const char *s) {
    if (!p || !s || !s[0]) return "";
    if ((p->slot_used + 1) * 4 > p->slot_cap * 3) {
        grow(p);
        /* Out of memory: keep one slot free so probing always ends. */
        if (p->slot_used + 1 >= p->slot_cap) return strpool_add(p, s);
    }
    size_t i = find_slot(p, s);
    if (p->slots[i]) return p->slots[i];
    const char *m = strpool_add(p, s);
    if (m[0]) {
        p->slots[i] = m;
        p->slot_used++;
    }
    return m;
}
