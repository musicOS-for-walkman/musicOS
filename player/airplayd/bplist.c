/* airplayd/bplist.c - compact Apple binary plist (bplist00) encoder/decoder. */
#include "airplayd/bplist.h"

#include <stdlib.h>
#include <string.h>

static BpNode *bp_alloc(BpType t) {
    BpNode *n = calloc(1, sizeof(*n));
    if (n) n->type = t;
    return n;
}

BpNode *bp_bool(int v) {
    BpNode *n = bp_alloc(BP_BOOL);
    if (n) n->u.bval = v ? 1 : 0;
    return n;
}

BpNode *bp_uint(uint64_t v) {
    BpNode *n = bp_alloc(BP_UINT);
    if (n) n->u.uval = v;
    return n;
}

BpNode *bp_str(const char *s) {
    BpNode *n = bp_alloc(BP_STRING);
    if (!n) return NULL;
    size_t l = s ? strlen(s) : 0;
    n->u.str.s = malloc(l + 1);
    if (!n->u.str.s) { free(n); return NULL; }
    if (l) memcpy(n->u.str.s, s, l);
    n->u.str.s[l] = 0;
    n->u.str.len = l;
    return n;
}

BpNode *bp_data(const uint8_t *d, size_t len) {
    BpNode *n = bp_alloc(BP_DATA);
    if (!n) return NULL;
    if (len > 0) {
        n->u.data.d = malloc(len);
        if (!n->u.data.d) { free(n); return NULL; }
        memcpy(n->u.data.d, d, len);
    }
    n->u.data.len = len;
    return n;
}

BpNode *bp_array(void) { return bp_alloc(BP_ARRAY); }
BpNode *bp_dict(void)  { return bp_alloc(BP_DICT); }

int bp_array_add(BpNode *arr, BpNode *item) {
    if (!arr || arr->type != BP_ARRAY || !item) return -1;
    if (arr->u.arr.count == arr->u.arr.cap) {
        size_t nc = arr->u.arr.cap ? arr->u.arr.cap * 2 : 8;
        BpNode **p = realloc(arr->u.arr.items, nc * sizeof(*p));
        if (!p) return -1;
        arr->u.arr.items = p;
        arr->u.arr.cap = nc;
    }
    arr->u.arr.items[arr->u.arr.count++] = item;
    return 0;
}

int bp_dict_set(BpNode *dict, const char *key, BpNode *val) {
    if (!dict || dict->type != BP_DICT || !key || !val) return -1;
    if (dict->u.dict.count == dict->u.dict.cap) {
        size_t nc = dict->u.dict.cap ? dict->u.dict.cap * 2 : 8;
        BpEntry *p = realloc(dict->u.dict.entries, nc * sizeof(*p));
        if (!p) return -1;
        dict->u.dict.entries = p;
        dict->u.dict.cap = nc;
    }
    char *k = strdup(key);
    if (!k) return -1;
    dict->u.dict.entries[dict->u.dict.count].key = k;
    dict->u.dict.entries[dict->u.dict.count].val = val;
    dict->u.dict.count++;
    return 0;
}

void bp_free(BpNode *n) {
    if (!n) return;
    switch (n->type) {
    case BP_STRING: free(n->u.str.s); break;
    case BP_DATA:   free(n->u.data.d); break;
    case BP_ARRAY:
        for (size_t i = 0; i < n->u.arr.count; i++) bp_free(n->u.arr.items[i]);
        free(n->u.arr.items);
        break;
    case BP_DICT:
        for (size_t i = 0; i < n->u.dict.count; i++) {
            free(n->u.dict.entries[i].key);
            bp_free(n->u.dict.entries[i].val);
        }
        free(n->u.dict.entries);
        break;
    default:
        break;
    }
    free(n);
}

/* ---- Encoder --------------------------------------------------------- */

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
} ByteBuf;

static int bb_put(ByteBuf *b, const void *data, size_t n) {
    if (b->len + n > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 512;
        while (nc < b->len + n) nc *= 2;
        uint8_t *p = realloc(b->buf, nc);
        if (!p) return -1;
        b->buf = p;
        b->cap = nc;
    }
    if (n) memcpy(b->buf + b->len, data, n);
    b->len += n;
    return 0;
}

static int bb_u8(ByteBuf *b, uint8_t v) { return bb_put(b, &v, 1); }

static int bb_be(ByteBuf *b, uint64_t v, int bytes) {
    uint8_t tmp[8];
    for (int i = bytes - 1; i >= 0; i--) {
        tmp[i] = (uint8_t)(v & 0xFF);
        v >>= 8;
    }
    return bb_put(b, tmp, (size_t)bytes);
}

typedef struct {
    const BpNode **objs;
    size_t count;
    size_t cap;
    BpNode **owned_keys; /* temporary string nodes for dict keys */
    size_t owned_count;
    size_t owned_cap;
} ObjList;

static int ol_add(ObjList *ol, const BpNode *n) {
    if (ol->count == ol->cap) {
        size_t nc = ol->cap ? ol->cap * 2 : 32;
        const BpNode **p = realloc(ol->objs, nc * sizeof(*p));
        if (!p) return -1;
        ol->objs = p;
        ol->cap = nc;
    }
    int idx = (int)ol->count;
    ol->objs[ol->count++] = n;
    return idx;
}

static int ol_add_key(ObjList *ol, const char *key) {
    BpNode *kn = bp_str(key);
    if (!kn) return -1;
    if (ol->owned_count == ol->owned_cap) {
        size_t nc = ol->owned_cap ? ol->owned_cap * 2 : 32;
        BpNode **p = realloc(ol->owned_keys, nc * sizeof(*p));
        if (!p) { bp_free(kn); return -1; }
        ol->owned_keys = p;
        ol->owned_cap = nc;
    }
    ol->owned_keys[ol->owned_count++] = kn;
    return ol_add(ol, kn);
}

static int ol_collect(ObjList *ol, const BpNode *n) {
    int idx = ol_add(ol, n);
    if (idx < 0) return -1;
    if (n->type == BP_ARRAY) {
        for (size_t i = 0; i < n->u.arr.count; i++)
            if (ol_collect(ol, n->u.arr.items[i]) < 0) return -1;
    } else if (n->type == BP_DICT) {
        for (size_t i = 0; i < n->u.dict.count; i++)
            if (ol_add_key(ol, n->u.dict.entries[i].key) < 0) return -1;
        for (size_t i = 0; i < n->u.dict.count; i++)
            if (ol_collect(ol, n->u.dict.entries[i].val) < 0) return -1;
    }
    return idx;
}

static int ol_find(const ObjList *ol, const BpNode *n) {
    for (size_t i = 0; i < ol->count; i++)
        if (ol->objs[i] == n) return (int)i;
    return -1;
}

static int ol_find_key(const ObjList *ol, const char *key, size_t start_hint) {
    for (size_t i = start_hint; i < ol->count; i++) {
        if (ol->objs[i]->type == BP_STRING &&
            strcmp(ol->objs[i]->u.str.s, key) == 0)
            return (int)i;
    }
    return -1;
}

static int write_tag_len(ByteBuf *b, uint8_t hi_nibble, size_t count) {
    if (count < 15) {
        return bb_u8(b, (uint8_t)(hi_nibble | count));
    }
    if (bb_u8(b, (uint8_t)(hi_nibble | 0x0F)) != 0) return -1;
    if (count <= 0xFF) {
        if (bb_u8(b, 0x10) != 0) return -1;
        return bb_u8(b, (uint8_t)count);
    }
    if (count <= 0xFFFF) {
        if (bb_u8(b, 0x11) != 0) return -1;
        return bb_be(b, count, 2);
    }
    if (bb_u8(b, 0x12) != 0) return -1;
    return bb_be(b, count, 4);
}

int bp_encode(const BpNode *root, uint8_t **out, size_t *out_len) {
    if (!root || !out || !out_len) return -1;
    ObjList ol;
    memset(&ol, 0, sizeof(ol));
    if (ol_collect(&ol, root) < 0) goto fail;

    int ref_size = (ol.count <= 255) ? 1 : 2;
    ByteBuf bb = {0};
    if (bb_put(&bb, "bplist00", 8) != 0) goto fail_bb;

    uint64_t *offsets = calloc(ol.count, sizeof(uint64_t));
    if (!offsets) goto fail_bb;

    for (size_t i = 0; i < ol.count; i++) {
        const BpNode *n = ol.objs[i];
        offsets[i] = bb.len;
        switch (n->type) {
        case BP_BOOL:
            if (bb_u8(&bb, n->u.bval ? 0x09 : 0x08) != 0) goto fail_off;
            break;
        case BP_UINT: {
            uint64_t v = n->u.uval;
            if (v <= 0xFF) {
                if (bb_u8(&bb, 0x10) != 0 || bb_be(&bb, v, 1) != 0) goto fail_off;
            } else if (v <= 0xFFFF) {
                if (bb_u8(&bb, 0x11) != 0 || bb_be(&bb, v, 2) != 0) goto fail_off;
            } else if (v <= 0xFFFFFFFFULL) {
                if (bb_u8(&bb, 0x12) != 0 || bb_be(&bb, v, 4) != 0) goto fail_off;
            } else {
                if (bb_u8(&bb, 0x13) != 0 || bb_be(&bb, v, 8) != 0) goto fail_off;
            }
            break;
        }
        case BP_STRING:
            if (write_tag_len(&bb, 0x50, n->u.str.len) != 0) goto fail_off;
            if (bb_put(&bb, n->u.str.s, n->u.str.len) != 0) goto fail_off;
            break;
        case BP_DATA:
            if (write_tag_len(&bb, 0x40, n->u.data.len) != 0) goto fail_off;
            if (bb_put(&bb, n->u.data.d, n->u.data.len) != 0) goto fail_off;
            break;
        case BP_ARRAY:
            if (write_tag_len(&bb, 0xA0, n->u.arr.count) != 0) goto fail_off;
            for (size_t j = 0; j < n->u.arr.count; j++) {
                int r = ol_find(&ol, n->u.arr.items[j]);
                if (r < 0 || bb_be(&bb, (uint64_t)r, ref_size) != 0) goto fail_off;
            }
            break;
        case BP_DICT:
            if (write_tag_len(&bb, 0xD0, n->u.dict.count) != 0) goto fail_off;
            for (size_t j = 0; j < n->u.dict.count; j++) {
                int r = ol_find_key(&ol, n->u.dict.entries[j].key, i + 1);
                if (r < 0 || bb_be(&bb, (uint64_t)r, ref_size) != 0) goto fail_off;
            }
            for (size_t j = 0; j < n->u.dict.count; j++) {
                int r = ol_find(&ol, n->u.dict.entries[j].val);
                if (r < 0 || bb_be(&bb, (uint64_t)r, ref_size) != 0) goto fail_off;
            }
            break;
        }
    }

    uint64_t off_table_offset = bb.len;
    int off_size = (off_table_offset <= 0xFF) ? 1 :
                   (off_table_offset <= 0xFFFF) ? 2 : 4;
    for (size_t i = 0; i < ol.count; i++) {
        if (bb_be(&bb, offsets[i], off_size) != 0) goto fail_off;
    }

    /* 32-byte trailer */
    uint8_t trailer[32];
    memset(trailer, 0, sizeof(trailer));
    trailer[6] = (uint8_t)off_size;
    trailer[7] = (uint8_t)ref_size;
    uint64_t num_objs = ol.count;
    for (int i = 0; i < 8; i++) trailer[15 - i] = (uint8_t)(num_objs >> (i * 8));
    /* top_object = 0 (bytes 16..23 already 0) */
    for (int i = 0; i < 8; i++) trailer[31 - i] = (uint8_t)(off_table_offset >> (i * 8));
    if (bb_put(&bb, trailer, 32) != 0) goto fail_off;

    free(offsets);
    for (size_t i = 0; i < ol.owned_count; i++) bp_free(ol.owned_keys[i]);
    free(ol.owned_keys);
    free(ol.objs);

    *out = bb.buf;
    *out_len = bb.len;
    return 0;

fail_off:
    free(offsets);
fail_bb:
    free(bb.buf);
fail:
    for (size_t i = 0; i < ol.owned_count; i++) bp_free(ol.owned_keys[i]);
    free(ol.owned_keys);
    free(ol.objs);
    return -1;
}

/* ---- Decoder --------------------------------------------------------- */

static uint64_t read_be(const uint8_t *p, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v = (v << 8) | p[i];
    return v;
}

typedef struct {
    const uint8_t *buf;
    size_t len;
    uint64_t num_objs;
    uint64_t off_table;
    int off_size;
    int ref_size;
} BpDec;

static int dec_read_len(const BpDec *d, size_t *pos, uint8_t lo, uint64_t *out) {
    if (lo < 0x0F) { *out = lo; return 0; }
    if (*pos >= d->len) return -1;
    uint8_t m = d->buf[(*pos)++];
    if ((m & 0xF0) != 0x10) return -1;
    int nb = 1 << (m & 0x0F);
    if (nb > 8 || *pos + (size_t)nb > d->len) return -1;
    *out = read_be(d->buf + *pos, nb);
    *pos += (size_t)nb;
    return 0;
}

static BpNode *dec_obj(const BpDec *d, uint64_t idx, int depth) {
    if (depth > 16 || idx >= d->num_objs) return NULL;
    size_t ot = (size_t)(d->off_table + idx * (uint64_t)d->off_size);
    if (ot + (size_t)d->off_size > d->len) return NULL;
    size_t pos = (size_t)read_be(d->buf + ot, d->off_size);
    if (pos >= d->len) return NULL;

    uint8_t marker = d->buf[pos++];
    uint8_t hi = marker & 0xF0;
    uint8_t lo = marker & 0x0F;

    if (marker == 0x08) return bp_bool(0);
    if (marker == 0x09) return bp_bool(1);
    if (marker == 0x00) return bp_uint(0); /* null -> 0 */

    if (hi == 0x10) {
        int nb = 1 << lo;
        if (nb > 8 || pos + (size_t)nb > d->len) return NULL;
        return bp_uint(read_be(d->buf + pos, nb));
    }
    if (hi == 0x20 || hi == 0x30) {
        /* real / date: skip cleanly as uint 0 */
        return bp_uint(0);
    }
    if (hi == 0x40) {
        uint64_t n = 0;
        if (dec_read_len(d, &pos, lo, &n) != 0 || pos + n > d->len) return NULL;
        return bp_data(d->buf + pos, (size_t)n);
    }
    if (hi == 0x50) {
        uint64_t n = 0;
        if (dec_read_len(d, &pos, lo, &n) != 0 || pos + n > d->len) return NULL;
        BpNode *s = bp_alloc(BP_STRING);
        if (!s) return NULL;
        s->u.str.s = malloc((size_t)n + 1);
        if (!s->u.str.s) { free(s); return NULL; }
        memcpy(s->u.str.s, d->buf + pos, (size_t)n);
        s->u.str.s[n] = 0;
        s->u.str.len = (size_t)n;
        return s;
    }
    if (hi == 0x60) {
        /* UTF-16BE string: convert BMP ASCII/basic chars to UTF-8 */
        uint64_t n = 0;
        if (dec_read_len(d, &pos, lo, &n) != 0 || pos + n * 2 > d->len) return NULL;
        char *tmp = malloc((size_t)n * 3 + 1);
        if (!tmp) return NULL;
        size_t o = 0;
        for (uint64_t i = 0; i < n; i++) {
            uint16_t ch = (uint16_t)read_be(d->buf + pos + i * 2, 2);
            if (ch < 0x80) tmp[o++] = (char)ch;
            else if (ch < 0x800) {
                tmp[o++] = (char)(0xC0 | (ch >> 6));
                tmp[o++] = (char)(0x80 | (ch & 0x3F));
            } else {
                tmp[o++] = (char)(0xE0 | (ch >> 12));
                tmp[o++] = (char)(0x80 | ((ch >> 6) & 0x3F));
                tmp[o++] = (char)(0x80 | (ch & 0x3F));
            }
        }
        tmp[o] = 0;
        BpNode *s = bp_str(tmp);
        free(tmp);
        return s;
    }
    if (hi == 0xA0) {
        uint64_t cnt = 0;
        if (dec_read_len(d, &pos, lo, &cnt) != 0) return NULL;
        if (cnt > 1024 || pos + cnt * (uint64_t)d->ref_size > d->len) return NULL;
        BpNode *arr = bp_array();
        if (!arr) return NULL;
        for (uint64_t i = 0; i < cnt; i++) {
            uint64_t r = read_be(d->buf + pos + i * (uint64_t)d->ref_size, d->ref_size);
            BpNode *item = dec_obj(d, r, depth + 1);
            if (item) bp_array_add(arr, item);
        }
        return arr;
    }
    if (hi == 0xD0) {
        uint64_t cnt = 0;
        if (dec_read_len(d, &pos, lo, &cnt) != 0) return NULL;
        if (cnt > 1024 || pos + cnt * 2 * (uint64_t)d->ref_size > d->len) return NULL;
        BpNode *dict = bp_dict();
        if (!dict) return NULL;
        size_t vals_pos = pos + (size_t)(cnt * (uint64_t)d->ref_size);
        for (uint64_t i = 0; i < cnt; i++) {
            uint64_t kr = read_be(d->buf + pos + i * (uint64_t)d->ref_size, d->ref_size);
            uint64_t vr = read_be(d->buf + vals_pos + i * (uint64_t)d->ref_size, d->ref_size);
            BpNode *kn = dec_obj(d, kr, depth + 1);
            BpNode *vn = dec_obj(d, vr, depth + 1);
            if (kn && kn->type == BP_STRING && vn) {
                bp_dict_set(dict, kn->u.str.s, vn);
            } else {
                bp_free(vn);
            }
            bp_free(kn);
        }
        return dict;
    }
    return bp_uint(0);
}

BpNode *bp_decode(const uint8_t *buf, size_t len) {
    if (!buf || len < 40 || memcmp(buf, "bplist00", 8) != 0) return NULL;
    const uint8_t *tr = buf + len - 32;
    BpDec d;
    d.buf = buf;
    d.len = len - 32;
    d.off_size = tr[6];
    d.ref_size = tr[7];
    d.num_objs = read_be(tr + 8, 8);
    uint64_t top = read_be(tr + 16, 8);
    d.off_table = read_be(tr + 24, 8);
    if (d.off_size < 1 || d.off_size > 8 || d.ref_size < 1 || d.ref_size > 8)
        return NULL;
    if (d.off_table > d.len || d.num_objs == 0 || d.num_objs > 65536)
        return NULL;
    return dec_obj(&d, top, 0);
}

const BpNode *bp_dict_get(const BpNode *dict, const char *key) {
    if (!dict || dict->type != BP_DICT || !key) return NULL;
    for (size_t i = 0; i < dict->u.dict.count; i++) {
        if (strcmp(dict->u.dict.entries[i].key, key) == 0)
            return dict->u.dict.entries[i].val;
    }
    return NULL;
}

int bp_get_u64(const BpNode *dict, const char *key, uint64_t *out) {
    const BpNode *n = bp_dict_get(dict, key);
    if (!n || n->type != BP_UINT) return -1;
    *out = n->u.uval;
    return 0;
}

const char *bp_get_str(const BpNode *dict, const char *key) {
    const BpNode *n = bp_dict_get(dict, key);
    if (!n || n->type != BP_STRING) return NULL;
    return n->u.str.s;
}
