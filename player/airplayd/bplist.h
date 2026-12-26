/* airplayd/bplist.h - compact Apple binary plist (bplist00) encoder/decoder. */
#ifndef AIRPLAYD_BPLIST_H
#define AIRPLAYD_BPLIST_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    BP_BOOL = 0,
    BP_UINT,
    BP_STRING,
    BP_DATA,
    BP_ARRAY,
    BP_DICT,
} BpType;

typedef struct BpNode BpNode;

typedef struct {
    char *key;
    BpNode *val;
} BpEntry;

struct BpNode {
    BpType type;
    union {
        int bval;
        uint64_t uval;
        struct { char *s; size_t len; } str;
        struct { uint8_t *d; size_t len; } data;
        struct { BpNode **items; size_t count; size_t cap; } arr;
        struct { BpEntry *entries; size_t count; size_t cap; } dict;
    } u;
};

BpNode *bp_bool(int v);
BpNode *bp_uint(uint64_t v);
BpNode *bp_str(const char *s);
BpNode *bp_data(const uint8_t *d, size_t len);
BpNode *bp_array(void);
BpNode *bp_dict(void);
int     bp_array_add(BpNode *arr, BpNode *item);
int     bp_dict_set(BpNode *dict, const char *key, BpNode *val);
void    bp_free(BpNode *n);

/* Encode tree to bplist00 bytes (caller frees *out). */
int     bp_encode(const BpNode *root, uint8_t **out, size_t *out_len);

/* Decode bplist00 bytes into tree (caller frees with bp_free). */
BpNode *bp_decode(const uint8_t *buf, size_t len);

/* Lookup helpers on BP_DICT. */
const BpNode *bp_dict_get(const BpNode *dict, const char *key);
int           bp_get_u64(const BpNode *dict, const char *key, uint64_t *out);
const char   *bp_get_str(const BpNode *dict, const char *key);

#endif
