// delta.c: store one object as "copy these bytes from that one, insert these new ones".
#include "craft.h"
#include <stdlib.h>
#include <string.h>

static bool varint(const uint8_t **p, const uint8_t *end, size_t *out) {
    size_t v = 0;
    for (int s = 0; *p < end && s < 63; s += 7) {
        uint8_t c = *(*p)++;
        v |= (size_t)(c & 127) << s;
        if (!(c & 128)) {
            *out = v;
            return true;
        }
    }
    return false;
}

bool delta_apply(const uint8_t *base, size_t bn, const uint8_t *d, size_t dn, Buf *out) {
    const uint8_t *end = d + dn;
    size_t from, to;
    if (!varint(&d, end, &from) || !varint(&d, end, &to) || from != bn) return false;
    if (to > (size_t)(end - d) * 0xffffff + 1) return false; // no instruction makes more than 16 MB
    out->len = 0;
    buf_add(out, NULL, 0);
    while (d < end) {
        uint8_t op = *d++;
        if (op & 128) {
            size_t off = 0, n = 0;
            for (int i = 0; i < 7; i++)
                if (op >> i & 1) {
                    if (d == end) return false;
                    if (i < 4)
                        off |= (size_t)*d++ << 8 * i;
                    else
                        n |= (size_t)*d++ << 8 * (i - 4);
                }
            if (!n) n = 0x10000;
            if (off > bn || n > bn - off || n > to - out->len) return false;
            buf_add(out, base + off, n);
        } else {
            if (!op || op > end - d || op > to - out->len) return false;
            buf_add(out, d, op);
            d += op;
        }
    }
    return out->len == to;
}

// The base is cut into 16-byte blocks, each filed under its hash. The target then slides a 16-byte window
// along, one byte at a time, updating the hash as it goes, and looks for a block that matches.
enum { W = 16, CHAIN = 32 };

#define MUL 0x08088405u

struct DeltaIndex {
    const uint8_t *base;
    size_t n;
    uint32_t mask, *head, *next, top;
};

static uint32_t window(const uint8_t *p) {
    uint32_t h = 0;
    for (int i = 0; i < W; i++) h = h * MUL + p[i] + 1;
    return h;
}

static uint32_t slot(uint32_t h, uint32_t mask) { return (h ^ h >> 15) * 0x9E3779B1u >> 7 & mask; }

DeltaIndex *delta_index(const uint8_t *base, size_t n) {
    DeltaIndex *x = xmalloc(sizeof *x);
    size_t blocks = n / W, size = 16;
    if (n > UINT32_MAX - 1) blocks = 0;
    while (size < blocks * 2) size *= 2;
    *x = (DeltaIndex){base, n, (uint32_t)size - 1, xmalloc(size * 4), xmalloc((blocks + 1) * 4), 1};
    for (int i = 1; i < W; i++) x->top *= MUL; // weight of the byte that leaves the window
    memset(x->head, 0, size * 4);
    for (size_t i = blocks; i > 0; i--) { // backwards, so chains start with the earliest block
        uint32_t s = slot(window(base + (i - 1) * W), x->mask);
        x->next[i] = x->head[s];
        x->head[s] = (uint32_t)i;
    }
    return x;
}

void delta_index_free(DeltaIndex *x) {
    if (x) {
        free(x->head);
        free(x->next);
        free(x);
    }
}

static void put_varint(Buf *b, size_t v) {
    uint8_t c;
    do {
        c = v & 127;
        v >>= 7;
        if (v) c |= 128;
        buf_add(b, &c, 1);
    } while (v);
}

static void put_insert(Buf *b, const uint8_t *p, size_t n) {
    while (n) {
        uint8_t k = n > 127 ? 127 : (uint8_t)n;
        buf_add(b, &k, 1);
        buf_add(b, p, k);
        p += k;
        n -= k;
    }
}

static void put_copy(Buf *b, size_t off, size_t n) {
    while (n) {
        size_t k = n > 0x10000 ? 0x10000 : n;
        uint8_t ins[8], *p = ins + 1;
        ins[0] = 128;
        for (int i = 0; i < 4; i++)
            if (off >> 8 * i & 255) {
                ins[0] |= (uint8_t)(1 << i);
                *p++ = (uint8_t)(off >> 8 * i);
            }
        for (int i = 0; i < 2 && k != 0x10000; i++)
            if (k >> 8 * i & 255) {
                ins[0] |= (uint8_t)(16 << i);
                *p++ = (uint8_t)(k >> 8 * i);
            }
        buf_add(b, ins, (size_t)(p - ins));
        off += k;
        n -= k;
    }
}

bool delta_make(const DeltaIndex *x, const uint8_t *t, size_t tn, size_t max, Buf *out) {
    out->len = 0;
    put_varint(out, x->n);
    put_varint(out, tn);
    size_t i = 0, lit = 0; // t[lit..i) still has to be inserted
    uint32_t h = tn >= W ? window(t) : 0;
    while (i + W <= tn) {
        size_t best = 0, from = 0;
        int tries = CHAIN;
        for (uint32_t k = x->head[slot(h, x->mask)]; k && tries--; k = x->next[k]) {
            size_t o = (size_t)(k - 1) * W, n = 0, lim = x->n - o < tn - i ? x->n - o : tn - i;
            if (best && (best >= lim || x->base[o + best] != t[i + best])) continue;
            while (n < lim && x->base[o + n] == t[i + n]) n++;
            if (n >= W && n > best) {
                best = n;
                from = o;
                if (n > 4096) break;
            }
        }
        if (!best) {
            if (i + W < tn) h = (h - (t[i] + 1u) * x->top) * MUL + t[i + W] + 1;
            i++;
            if (out->len + (i - lit) > max) return false;
            continue;
        }
        size_t at = i;
        while (at > lit && from && x->base[from - 1] == t[at - 1]) {
            at--;
            from--;
            best++;
        } // reclaim bytes before the block
        put_insert(out, t + lit, at - lit);
        put_copy(out, from, best);
        i = lit = at + best;
        if (out->len > max) return false;
        if (i + W <= tn) h = window(t + i);
    }
    put_insert(out, t + lit, tn - lit);
    return out->len <= max;
}
