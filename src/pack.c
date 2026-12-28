// pack.c: many objects in one file, most stored as differences from a similar object.
#include "craft.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <zlib.h>

enum { WINDOW = 10, DEPTH = 50, MAX_CHAIN = 4096, THREADS = 8 };

// ---- opening
typedef struct {
    char *path;
    const uint8_t *data, *idx;
    size_t n, in;
    uint32_t count;
} Pack;

static Pack *packs;
static size_t npacks, cpacks;
static bool loaded;

static const uint8_t *map_file(const char *path, size_t *n) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0) return NULL;
    if (fstat(fd, &st) || !st.st_size) {
        close(fd);
        return NULL;
    }
    void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    *n = (size_t)st.st_size;
    return p == MAP_FAILED ? NULL : p;
}

static bool idx_ok(const uint8_t *p, size_t n, uint32_t *count) {
    if (n < 1072 || memcmp(p, "\377tOc\0\0\0\2", 8)) return false;
    uint32_t last = 0;
    for (int i = 0; i < 256; i++) {
        uint32_t f = get32(p + 8 + 4 * i);
        if (f < last) return false;
        last = f;
    }
    *count = last;
    return (n - 1072) / 28 >= last;
}

static void packs_load(void) {
    if (loaded) return;
    loaded = true;
    DIR *d = opendir(".git/objects/pack");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        size_t k = strlen(e->d_name);
        if (k < 5 || strncmp(e->d_name, "pack-", 5) || strcmp(e->d_name + k - 4, ".idx")) continue;
        Pack p = {.path = xfmt(".git/objects/pack/%.*s", (int)(k - 4), e->d_name)};
        char *ip = xfmt("%s.idx", p.path), *dp = xfmt("%s.pack", p.path);
        p.idx = map_file(ip, &p.in);
        p.data = map_file(dp, &p.n);
        if (p.idx && !p.data) {
            munmap((void *)p.idx, p.in);
            free(p.path);
        } // half-removed pack: ignore it
        else if (!p.idx && access(ip, F_OK)) {
            if (p.data) munmap((void *)p.data, p.n);
            free(p.path);
        } // gc replaced it since we listed the folder
        else if (!p.idx || !idx_ok(p.idx, p.in, &p.count) || p.n < 32 || memcmp(p.data, "PACK", 4) ||
                 get32(p.data + 8) != p.count || memcmp(p.data + p.n - 20, p.idx + p.in - 40, 20))
            die("%s is corrupt or not supported", ip);
        else {
            GROW(packs, npacks, cpacks);
            packs[npacks++] = p;
        }
        free(ip);
        free(dp);
    }
    if (d) closedir(d);
}

static void cache_clear(void);

void packs_reload(void) {
    cache_clear();
    for (size_t i = 0; i < npacks; i++) {
        munmap((void *)packs[i].data, packs[i].n);
        munmap((void *)packs[i].idx, packs[i].in);
        free(packs[i].path);
    }
    npacks = 0;
    loaded = false;
}

static const uint8_t *pack_name(const Pack *p, uint32_t i) { return p->idx + 1032 + 20 * (size_t)i; }

static uint32_t lower(const Pack *p, const uint8_t *key) { // first name >= key
    uint32_t lo = key[0] ? get32(p->idx + 8 + 4 * (key[0] - 1)) : 0, hi = get32(p->idx + 8 + 4 * key[0]);
    while (lo < hi) {
        uint32_t m = lo + (hi - lo) / 2;
        if (memcmp(pack_name(p, m), key, 20) < 0)
            lo = m + 1;
        else
            hi = m;
    }
    return lo;
}

static size_t pack_off(const Pack *p, uint32_t i) {
    const uint8_t *t = p->idx + 1032 + 24 * (size_t)p->count;
    uint32_t v = get32(t + 4 * (size_t)i);
    if (!(v >> 31)) return v;
    const uint8_t *w = t + 4 * (size_t)p->count + 8 * (size_t)(v & 0x7fffffff);
    if (w + 48 > p->idx + p->in) die("%s.idx is corrupt", p->path);
    return (size_t)get32(w) << 32 | get32(w + 4);
}

static bool find(const Oid *o, Pack **p, size_t *off) {
    packs_load();
    for (size_t i = 0; i < npacks; i++) {
        uint32_t k = lower(&packs[i], o->b);
        if (k < packs[i].count && !memcmp(pack_name(&packs[i], k), o->b, 20)) {
            *p = &packs[i];
            *off = pack_off(*p, k);
            return true;
        }
    }
    return false;
}

bool pack_has(const Oid *o) {
    Pack *p;
    size_t off;
    return find(o, &p, &off);
}

void pack_each(void (*fn)(const Oid *, void *), void *ctx) {
    packs_load();
    for (size_t i = 0; i < npacks; i++)
        for (uint32_t k = 0; k < packs[i].count; k++) {
            Oid o;
            memcpy(o.b, pack_name(&packs[i], k), 20);
            fn(&o, ctx);
        }
}

int packs_verify(void) {
    int bad = 0;
    Oid a, b;
    packs_load();
    for (size_t i = 0; i < npacks; i++) {
        const Pack *p = &packs[i];
        sha1(p->data, p->n - 20, &a);
        sha1(p->idx, p->in - 20, &b);
        if (memcmp(a.b, p->data + p->n - 20, 20) || memcmp(b.b, p->idx + p->in - 20, 20)) {
            printf("%s is damaged\n", p->path);
            bad++;
        }
    }
    return bad;
}

int pack_prefix(const char *pre, Oid *out) {
    char full[41];
    Oid lo, o;
    int n = 0;
    size_t k = strlen(pre);
    memset(full, '0', 40);
    full[40] = 0;
    memcpy(full, pre, k);
    if (!unhex(full, &lo)) return 0;
    packs_load();
    for (size_t i = 0; i < npacks && n < 2; i++)
        for (uint32_t j = lower(&packs[i], lo.b); j < packs[i].count && n < 2; j++) {
            memcpy(o.b, pack_name(&packs[i], j), 20);
            if (strncmp(hex(&o), pre, k)) break;
            if (!n || !oid_eq(&o, out)) {
                *out = o;
                n++;
            }
        }
    return n;
}

// ---- entries
typedef struct {
    Type type;
    size_t size, back, body;
    Oid ref;
} Head;

static bool entry_head(const uint8_t *d, size_t n, size_t off, Head *h) {
    enum { BITS = 8 * sizeof(size_t) }; // 32 in the browser build
    size_t p = off;
    int s = 4;
    if (p >= n) return false;
    uint8_t c = d[p++];
    h->type = (Type)(c >> 4 & 7);
    h->size = c & 15;
    while (c & 128) {
        if (p >= n || s > BITS - 8) return false;
        c = d[p++];
        h->size |= (size_t)(c & 127) << s;
        s += 7;
    }
    if (h->type == T_OFS) {
        if (p >= n) return false;
        c = d[p++];
        h->back = c & 127;
        while (c & 128) {
            if (p >= n || h->back >> (BITS - 9)) return false;
            c = d[p++];
            h->back = (h->back + 1) << 7 | (c & 127);
        }
        if (!h->back || h->back > off) return false;
    } else if (h->type == T_REF) {
        if (n - p < 20) return false;
        memcpy(h->ref.b, d + p, 20);
        p += 20;
    } else if (h->type < T_COMMIT || h->type > T_TAG)
        return false;
    h->body = p;
    return true;
}

static bool inflate_at(const uint8_t *d, size_t n, size_t at, size_t size, Buf *out, size_t *used) {
    if (at > n || size > (n - at) * 1040 + 64) return false; // more than deflate can hold: a lie
    z_stream s = {0};
    if (inflateInit(&s) != Z_OK) return false;
    out->len = 0;
    buf_add(out, NULL, size);
    size_t in = 0, done = 0;
    int r = Z_OK;
    uint8_t spare;
    while (r == Z_OK) {
        size_t ai = n - at - in, ao = size - done;
        if (ai > 1u << 30) ai = 1u << 30;
        if (ao > 1u << 30) ao = 1u << 30;
        s.next_in = (Bytef *)d + at + in;
        s.avail_in = (uInt)ai;
        s.next_out = ao ? (Bytef *)out->p + done : &spare;
        s.avail_out = ao ? (uInt)ao : 1;
        uInt gave = s.avail_out;
        r = inflate(&s, Z_NO_FLUSH);
        size_t took = ai - s.avail_in, made = gave - s.avail_out;
        in += took;
        if (!ao && made) {
            r = Z_DATA_ERROR;
            break;
        }
        done += made;
        if (!took && !made) break;
    }
    inflateEnd(&s);
    if (used) *used = in;
    return r == Z_STREAM_END && done == size;
}

// A small cache of whole objects, so that a run of deltas on one base does not rebuild it every time.
enum { SLOTS = 512, CACHE_MAX = 64 << 20 };

static _Thread_local struct {
    const Pack *p;
    size_t off;
    Type t;
    Buf b;
} cache[SLOTS];

static _Thread_local size_t cached;

static size_t cslot(const Pack *p, size_t off) { return (off ^ off >> 9 ^ (uintptr_t)p >> 5) % SLOTS; }

static void cache_drop(size_t i) {
    cached -= cache[i].b.len;
    buf_free(&cache[i].b);
    cache[i].p = NULL;
}

static void cache_clear(void) {
    for (size_t i = 0; i < SLOTS; i++)
        if (cache[i].p) cache_drop(i);
}

static void cache_put(const Pack *p, size_t off, Type t, const Buf *b) {
    size_t i = cslot(p, off);
    if (b->len > CACHE_MAX / 8) return;
    if (cache[i].p) cache_drop(i);
    if (cached + b->len > CACHE_MAX) cache_clear();
    cache[i].p = p;
    cache[i].off = off;
    cache[i].t = t;
    buf_add(&cache[i].b, b->p, b->len);
    cached += b->len;
}

static void read_at(Pack *p, size_t off, Type *t, Buf *out) {
    size_t *chain = NULL, n = 0, cap = 0;
    Head h;
    Buf d = {0}, next = {0};
    for (;;) { // walk down to a whole object, remembering the deltas
        size_t i = cslot(p, off);
        if (cache[i].p == p && cache[i].off == off) {
            *t = cache[i].t;
            out->len = 0;
            buf_add(out, cache[i].b.p, cache[i].b.len);
            break;
        }
        if (!entry_head(p->data, p->n - 20, off, &h)) die("%s.pack is corrupt at byte %zu", p->path, off);
        if (h.type < T_OFS) {
            if (!inflate_at(p->data, p->n - 20, h.body, h.size, out, NULL))
                die("%s.pack is corrupt at byte %zu", p->path, off);
            *t = h.type;
            if (n) cache_put(p, off, *t, out);
            break;
        }
        if (n > MAX_CHAIN) die("%s.pack has an endless delta chain", p->path);
        GROW(chain, n, cap);
        chain[n++] = off;
        if (h.type == T_OFS)
            off -= h.back;
        else {
            uint32_t k = lower(p, h.ref.b);
            if (k >= p->count || memcmp(pack_name(p, k), h.ref.b, 20))
                die("%s.pack is missing a delta base", p->path);
            off = pack_off(p, k);
        }
    }
    while (n) {
        off = chain[--n];
        if (!entry_head(p->data, p->n - 20, off, &h) ||
            !inflate_at(p->data, p->n - 20, h.body, h.size, &d, NULL) ||
            !delta_apply((uint8_t *)out->p, out->len, (uint8_t *)d.p, d.len, &next))
            die("%s.pack is corrupt at byte %zu", p->path, off);
        Buf s = *out;
        *out = next;
        next = s;
        if (n) cache_put(p, off, *t, out);
    }
    free(chain);
    buf_free(&d);
    buf_free(&next);
}

bool pack_read(const Oid *o, Type *t, Buf *out) {
    Pack *p;
    size_t off;
    if (!find(o, &p, &off)) return false;
    read_at(p, off, t, out);
    return true;
}

size_t pack_size(const Oid *o) {
    Pack *p;
    size_t off;
    Head h;
    uint8_t first[24];
    if (!find(o, &p, &off)) return SIZE_MAX;
    if (!entry_head(p->data, p->n - 20, off, &h)) die("%s.pack is corrupt at byte %zu", p->path, off);
    if (h.type < T_OFS) return h.size;
    size_t left = p->n - 20 - h.body, v = 0;
    int i = 0, s = 0; // a delta starts with both sizes
    z_stream z = {.next_in = (Bytef *)p->data + h.body,
                  .avail_in = left > 4096 ? 4096 : (uInt)left,
                  .next_out = first,
                  .avail_out = sizeof first};
    memset(first, 0, sizeof first);
    if (inflateInit(&z) != Z_OK) die("out of memory");
    inflate(&z, Z_SYNC_FLUSH);
    inflateEnd(&z);
    while (i < 10 && first[i] & 128) i++;
    do {
        v |= (size_t)(first[++i] & 127) << s;
        s += 7;
    } while (first[i] & 128 && i < 22 && s < 63);
    return v;
}

static void run_threads(void *(*fn)(void *), void *arg, int n) {
    pthread_t t[THREADS];
    int k = 0;
    for (; k < n - 1; k++)
        if (pthread_create(&t[k], NULL, fn, arg)) break;
    fn(arg);
    while (k) pthread_join(t[--k], NULL);
}

static int cores(size_t work) {
    long c = sysconf(_SC_NPROCESSORS_ONLN);
    int n = c > THREADS ? THREADS : c < 1 ? 1 : (int)c;
    return work < 256 ? 1 : n;
}

// ---- indexing a pack from the network
typedef struct {
    size_t off, end, base;
    Oid oid, ref;
    uint32_t crc;
    uint8_t type, stored;
} Obj; // base: offset, for OFS

typedef struct {
    const uint8_t *d;
    size_t n;
    Obj *o;
    uint32_t count;
    uint32_t *byofs, *byref, nofs, nref;
    atomic_uint next, solved;
    atomic_bool bad;
} Job;

static Job *sorting;

static int by_base(const void *a, const void *b) {
    size_t x = sorting->o[*(const uint32_t *)a].base, y = sorting->o[*(const uint32_t *)b].base;
    return x < y ? -1 : x > y;
}

static int by_ref(const void *a, const void *b) {
    return oid_cmp(&sorting->o[*(const uint32_t *)a].ref, &sorting->o[*(const uint32_t *)b].ref);
}

static int by_oid(const void *a, const void *b) {
    return oid_cmp(&sorting->o[*(const uint32_t *)a].oid, &sorting->o[*(const uint32_t *)b].oid);
}

static void solve(Job *j, uint32_t i, Type type, const Buf *data, int depth);

static void child(Job *j, uint32_t c, Type type, const Buf *base, int depth) {
    Head h;
    Buf d = {0}, full = {0};
    if (entry_head(j->d, j->n, j->o[c].off, &h) && inflate_at(j->d, j->n, h.body, h.size, &d, NULL) &&
        delta_apply((uint8_t *)base->p, base->len, (uint8_t *)d.p, d.len, &full)) {
        buf_free(&d);
        solve(j, c, type, &full, depth + 1);
    } else
        j->bad = true;
    buf_free(&d);
    buf_free(&full);
}

static void solve(Job *j, uint32_t i, Type type, const Buf *data, int depth) {
    Obj *o = &j->o[i];
    if (depth > MAX_CHAIN) {
        j->bad = true;
        return;
    }
    hash_object(type, data->p, data->len, &o->oid);
    o->type = (uint8_t)type;
    j->solved++;
    uint32_t lo = 0, hi = j->nofs;
    while (lo < hi) {
        uint32_t m = (lo + hi) / 2;
        if (j->o[j->byofs[m]].base < o->off)
            lo = m + 1;
        else
            hi = m;
    }
    for (; lo < j->nofs && j->o[j->byofs[lo]].base == o->off && !j->bad; lo++)
        child(j, j->byofs[lo], type, data, depth);
    lo = 0;
    hi = j->nref;
    while (lo < hi) {
        uint32_t m = (lo + hi) / 2;
        if (oid_cmp(&j->o[j->byref[m]].ref, &o->oid) < 0)
            lo = m + 1;
        else
            hi = m;
    }
    for (; lo < j->nref && oid_eq(&j->o[j->byref[lo]].ref, &o->oid) && !j->bad; lo++)
        if (!j->o[j->byref[lo]].type) child(j, j->byref[lo], type, data, depth);
}

static void *solver(void *v) {
    Job *j = v;
    Buf b = {0};
    Head h;
    for (uint32_t i; (i = j->next++) < j->count && !j->bad;) {
        if (j->o[i].stored >= T_OFS) continue;
        if (!entry_head(j->d, j->n, j->o[i].off, &h) || !inflate_at(j->d, j->n, h.body, h.size, &b, NULL)) {
            j->bad = true;
            break;
        }
        solve(j, i, h.type, &b, 0);
    }
    buf_free(&b);
    return NULL;
}

static void idx_build(Obj *o, uint32_t *order, uint32_t n, const Oid *sum, Buf *out) {
    uint8_t w[8];
    uint32_t k = 0, big = 0;
    Oid check;
    out->len = 0;
    buf_add(out, "\377tOc\0\0\0\2", 8);
    for (int f = 0; f < 256; f++) {
        while (k < n && o[order[k]].oid.b[0] <= f) k++;
        put32(w, k);
        buf_add(out, w, 4);
    }
    for (uint32_t i = 0; i < n; i++) buf_add(out, o[order[i]].oid.b, 20);
    for (uint32_t i = 0; i < n; i++) {
        put32(w, o[order[i]].crc);
        buf_add(out, w, 4);
    }
    for (uint32_t i = 0; i < n; i++) {
        size_t v = o[order[i]].off;
        put32(w, v >> 31 ? 0x80000000u | big++ : (uint32_t)v);
        buf_add(out, w, 4);
    }
    for (uint32_t i = 0; i < n; i++) {
        size_t v = o[order[i]].off;
        if (v >> 31) {
            put32(w, (uint32_t)(v >> 32));
            put32(w + 4, (uint32_t)v);
            buf_add(out, w, 8);
        }
    }
    buf_add(out, sum->b, 20);
    sha1(out->p, out->len, &check);
    buf_add(out, check.b, 20);
}

static bool index_bytes(const uint8_t *d, size_t n, char *err, size_t en, Buf *idx, Oid *sum,
                        uint32_t *count) {
#define FAIL(...)                       \
    do {                                \
        snprintf(err, en, __VA_ARGS__); \
        goto done;                      \
    } while (0)
    Job j = {.d = d, .n = n - 20};
    uint32_t *order = NULL;
    Buf b = {0};
    Oid real;
    bool ok = false;
    if (n < 32 || memcmp(d, "PACK", 4) || (get32(d + 4) != 2 && get32(d + 4) != 3)) FAIL("not a pack file");
    j.count = get32(d + 8);
    sha1(d, n - 20, &real);
    if (memcmp(real.b, d + n - 20, 20)) FAIL("the checksum does not match");
    if (j.count > (n - 32) / 9)
        FAIL("it claims more objects than it can hold"); // header byte plus an empty zlib stream
    size_t slots = (size_t)j.count + 1;
    j.o = xmalloc(slots * sizeof(Obj));
    memset(j.o, 0, slots * sizeof(Obj));
    j.byofs = xmalloc(slots * 4);
    j.byref = xmalloc(slots * 4);
    order = xmalloc(slots * 4);
    size_t off = 12;
    for (uint32_t i = 0; i < j.count; i++) { // entries only end where their zlib stream ends
        Head h;
        size_t used;
        Obj *o = &j.o[i];
        if (!entry_head(d, j.n, off, &h) || !inflate_at(d, j.n, h.body, h.size, &b, &used))
            FAIL("the object at byte %zu is damaged", off);
        o->off = off;
        o->stored = (uint8_t)h.type;
        order[i] = i;
        if (h.type == T_OFS) {
            o->base = off - h.back;
            j.byofs[j.nofs++] = i;
        }
        if (h.type == T_REF) {
            o->ref = h.ref;
            j.byref[j.nref++] = i;
        }
        o->end = off = h.body + used;
        o->crc = (uint32_t)crc32_z(0, d + o->off, o->end - o->off);
    }
    if (off != j.n) FAIL("there is extra data after the last object");
    sorting = &j;
    if (j.nofs) qsort(j.byofs, j.nofs, 4, by_base);
    if (j.nref) qsort(j.byref, j.nref, 4, by_ref);
    run_threads(solver, &j, cores(j.count));
    if (j.bad) FAIL("a delta in it is damaged");
    if (j.solved != j.count) FAIL("%u deltas have no base", j.count - j.solved);
    if (j.count) qsort(order, j.count, 4, by_oid);
    for (uint32_t i = 1; i < j.count; i++)
        if (oid_eq(&j.o[order[i]].oid, &j.o[order[i - 1]].oid)) FAIL("it holds the same object twice");
    idx_build(j.o, order, j.count, &real, idx);
    *sum = real;
    *count = j.count;
    ok = true;
done:
    free(j.o);
    free(j.byofs);
    free(j.byref);
    free(order);
    buf_free(&b);
    return ok;
#undef FAIL
}

bool pack_index(const char *path, char *err, size_t en, Buf *idx, Oid *sum, uint32_t *count) {
    size_t n;
    const uint8_t *d = map_file(path, &n);
    if (!d || n < 32) {
        snprintf(err, en, "not a pack file");
        return false;
    }
    bool ok = index_bytes(d, n, err, en, idx, sum, count);
    munmap((void *)d, n);
    return ok;
}

// The index goes in last: a pack without one is ignored, so stopping in between is harmless.
static void adopt(const char *pack_tmp, const Buf *idx, const Oid *sum) {
    char dst[100], it[] = ".git/objects/pack/tmp_idx_XXXXXX";
    int fd = temp_file(it);
    write_all(fd, idx->p, idx->len);
    fchmod(fd, 0444);
    sync_fd(fd);
    close(fd);
    snprintf(dst, sizeof dst, ".git/objects/pack/pack-%s.pack", hex(sum));
    rename_file(pack_tmp, dst);
    snprintf(dst, sizeof dst, ".git/objects/pack/pack-%s.idx", hex(sum));
    rename_file(it, dst);
    sync_dir_of(dst);
    packs_reload();
}

void pack_install(const char *tmp) {
    char err[200];
    Buf idx = {0};
    Oid sum;
    uint32_t count;
    if (!pack_index(tmp, err, sizeof err, &idx, &sum, &count)) die("the received pack is not valid: %s", err);
    if (count)
        adopt(tmp, &idx, &sum);
    else {
        unlink(tmp);
        temp_done(tmp);
    }
    buf_free(&idx);
}

// ---- writing
// Similar objects sit next to each other after sorting by type, then file name, then size. Each object is
// tried against the ten before it, and stored as a delta when that is smaller.
uint32_t name_hash(const char *s) {
    uint32_t h = 0;
    for (; *s; s++)
        if (*s != ' ') h = (h >> 2) + ((uint32_t)(uint8_t)*s << 24);
    return h;
}

typedef struct {
    PackItem *it;
    size_t n;
    int64_t *base;
    uint8_t *depth;
    Buf *delta;
    atomic_size_t next;
} Search;

static int by_likeness(const void *a, const void *b) {
    const PackItem *x = a, *y = b;
    if (x->type != y->type) return (int)x->type - (int)y->type;
    if (x->name != y->name) return x->name < y->name ? 1 : -1;
    if (x->size != y->size) return x->size < y->size ? 1 : -1;
    return oid_cmp(&x->oid, &y->oid);
}

static void *searcher(void *v) {
    Search *s = v;
    for (size_t lo; (lo = atomic_fetch_add(&s->next, 1024)) < s->n;) {
        struct {
            size_t i;
            Buf b;
            DeltaIndex *x;
        } win[WINDOW] = {0};

        size_t hi = lo + 1024 < s->n ? lo + 1024 : s->n;
        Buf d = {0};
        for (size_t i = lo; i < hi; i++) {
            size_t w = i % WINDOW;
            Type t;
            PackItem *me = &s->it[i];
            delta_index_free(win[w].x);
            win[w].x = NULL;
            win[w].i = SIZE_MAX;
            if (me->size < 50 || me->size > 128u << 20) continue;
            if (!odb_read(&me->oid, &t, &win[w].b)) die("object %s is missing", hex(&me->oid));
            size_t best = me->size / 2;
            win[w].i = i;
            for (size_t k = 1; k < WINDOW && k <= i - lo; k++) {
                size_t c = i - k, q = c % WINDOW;
                if (win[q].i != c || s->it[c].type != me->type || s->depth[c] >= DEPTH ||
                    s->it[c].size / 32 > me->size)
                    continue;
                size_t max = best * (size_t)(DEPTH - s->depth[c]) / DEPTH; // prefer shallow chains
                if (max < 8) continue;
                if (!win[q].x) win[q].x = delta_index((uint8_t *)win[q].b.p, win[q].b.len);
                if (delta_make(win[q].x, (uint8_t *)win[w].b.p, win[w].b.len, max, &d) && d.len < best) {
                    best = d.len;
                    s->base[i] = (int64_t)c;
                    s->depth[i] = s->depth[c] + 1;
                    Buf swap = s->delta[i];
                    s->delta[i] = d;
                    d = swap;
                }
            }
        }
        for (int k = 0; k < WINDOW; k++) {
            buf_free(&win[k].b);
            delta_index_free(win[k].x);
        }
        buf_free(&d);
    }
    cache_clear();
    return NULL;
}

typedef struct {
    Search *s;
    Obj *o;
    int fd;
    size_t off, deltas;
    Buf out;
} Writer;

static void emit(Writer *w, const void *p, size_t n) {
    buf_add(&w->out, p, n);
    w->off += n;
}

static void spill(Writer *w) {
    if (w->out.len) {
        write_all(w->fd, w->out.p, w->out.len);
        w->out.len = 0;
    }
}

static void put_obj(Writer *w, size_t i) {
    Search *s = w->s;
    uint8_t h[32];
    int n = 0;
    Type t;
    Buf raw = {0}, z = {0};
    if (w->o[i].off) return;
    if (s->base[i] >= 0) put_obj(w, (size_t)s->base[i]); // at most DEPTH deep
    const Buf *body = &s->delta[i];
    if (s->base[i] < 0) {
        if (!odb_read(&s->it[i].oid, &t, &raw)) die("object %s is missing", hex(&s->it[i].oid));
        body = &raw;
    }
    size_t size = body->len;
    uint8_t c = (uint8_t)((s->base[i] < 0 ? s->it[i].type : T_OFS) << 4 | (size & 15));
    for (size >>= 4; size; size >>= 7) {
        h[n++] = c | 128;
        c = size & 127;
    }
    h[n++] = c;
    if (s->base[i] >= 0) {
        size_t back = w->off - w->o[s->base[i]].off;
        uint8_t v[10];
        int k = 10;
        v[--k] = back & 127;
        while (back >>= 7) v[--k] = 128 | (--back & 127);
        memcpy(h + n, v + k, (size_t)(10 - k));
        n += 10 - k;
        w->deltas++;
    }
    deflate_buf(body->p, body->len, 6, &z);
    w->o[i].oid = s->it[i].oid;
    w->o[i].off = w->off;
    w->o[i].crc = (uint32_t)crc32_z(crc32_z(0, h, (size_t)n), (Bytef *)z.p, z.len);
    emit(w, h, (size_t)n);
    emit(w, z.p, z.len);
    if (w->out.len > 1 << 20) spill(w);
    buf_free(&raw);
    buf_free(&z);
    buf_free(&s->delta[i]);
}

size_t pack_write(PackItem *it, size_t n, int fd, Oid *sum, char *idx_tmp, size_t *deltas) {
    if (n > UINT32_MAX) die("too many objects for one pack");
    odb_flush();
    packs_load();
    for (size_t i = 0; i < n; i++) it[i].size = odb_size(&it[i].oid);
    if (n) qsort(it, n, sizeof *it, by_likeness);
    Search s = {
        .it = it, .n = n, .base = xmalloc(n * 8), .depth = xmalloc(n), .delta = xmalloc(n * sizeof(Buf))};
    memset(s.base, -1, n * 8);
    memset(s.depth, 0, n);
    memset(s.delta, 0, n * sizeof(Buf));
    run_threads(searcher, &s, cores(n));
    Writer w = {.s = &s, .o = xmalloc((n + 1) * sizeof(Obj)), .fd = fd};
    memset(w.o, 0, (n + 1) * sizeof(Obj));
    uint8_t h[12] = "PACK";
    put32(h + 4, 2);
    put32(h + 8, (uint32_t)n);
    emit(&w, h, 12);
    for (size_t i = 0; i < n; i++) put_obj(&w, i);
    spill(&w);
    Buf all = {0};
    // The checksum covers the finished file, so read it back: that also proves the bytes arrived.
    {
        off_t end = lseek(fd, 0, SEEK_END);
        void *m = mmap(NULL, (size_t)end, PROT_READ, MAP_SHARED, fd, 0);
        if (m == MAP_FAILED) die("cannot read the new pack back");
        sha1(m, (size_t)end, sum);
        munmap(m, (size_t)end);
    }
    write_all(fd, sum->b, 20);
    if (idx_tmp) {
        uint32_t *order = xmalloc((n + 1) * 4);
        for (uint32_t i = 0; i < n; i++) order[i] = i;
        Job j = {.o = w.o};
        sorting = &j;
        if (n) qsort(order, n, 4, by_oid);
        idx_build(w.o, order, (uint32_t)n, sum, &all);
        int f = temp_file(idx_tmp);
        write_all(f, all.p, all.len);
        fchmod(f, 0444);
        sync_fd(f);
        close(f);
        free(order);
        buf_free(&all);
    }
    if (deltas) *deltas = w.deltas;
    free(s.base);
    free(s.depth);
    free(s.delta);
    free(w.o);
    buf_free(&w.out);
    return w.off + 20;
}

// ---- gc
static void collect(const Oid *o, void *v) { oids_add(v, o); }

static void collect_ref(const char *name, const Oid *o, void *v) {
    (void)name;
    oids_add(v, o);
}

static void drop_loose(const Oid *o, const char *path, void *v) {
    if (map_get(v, o)) remove_file(path);
}

void gc(void) {
    Oids tips = {0};
    PackItem *it;
    size_t n, deltas;
    Oid head, sum;
    Index ix;
    odb_flush();
    if (ref_read("HEAD", &head)) oids_add(&tips, &head);
    if (ref_read("MERGE_HEAD", &head)) oids_add(&tips, &head);
    if (ref_read("ORIG_HEAD", &head)) oids_add(&tips, &head);
    ref_each("refs/", collect_ref, &tips);
    reflog_oids(collect, &tips);
    index_load(&ix);
    for (size_t i = 0; i < ix.n; i++)
        if (ix.e[i].mode != 0160000) oids_add(&tips, &ix.e[i].oid);
    size_t k = 0;
    for (size_t i = 0; i < tips.n; i++)
        if (odb_has(&tips.v[i])) tips.v[k++] = tips.v[i]; // old log entries may be gone
    reachable(tips.v, k, NULL, 0, &it, &n);
    if (!n) {
        puts("Nothing to pack.");
        return;
    }
    OidMap in = {0};
    for (size_t i = 0; i < n; i++) map_put(&in, &it[i].oid, 1);
    char pt[] = ".git/objects/pack/tmp_pack_XXXXXX", xt[] = ".git/objects/pack/tmp_idx_XXXXXX", dst[100];
    make_parents(pt);
    int fd = temp_file(pt);
    size_t size = pack_write(it, n, fd, &sum, xt, &deltas);
    fchmod(fd, 0444);
    sync_fd(fd);
    close(fd);
    snprintf(dst, sizeof dst, ".git/objects/pack/pack-%s.pack", hex(&sum));
    rename_file(pt, dst);
    snprintf(dst, sizeof dst, ".git/objects/pack/pack-%s.idx", hex(&sum));
    rename_file(xt, dst);
    sync_dir_of(dst);
    remove_file(".git/objects/pack/multi-pack-index"); // it would name packs that are about to go
    // Only now may the old copies go, and only those the new pack really holds. Unreachable objects stay.
    for (size_t i = 0; i < npacks; i++) {
        bool all = !strstr(packs[i].path, hex(&sum));
        char *keep = xfmt("%s.keep", packs[i].path);
        if (access(keep, F_OK) == 0) all = false;
        for (uint32_t q = 0; all && q < packs[i].count; q++) {
            Oid o;
            memcpy(o.b, pack_name(&packs[i], q), 20);
            all = map_get(&in, &o) != NULL;
        }
        static const char *const ext[] = {"idx", "pack", "rev", "bitmap", "mtimes"};
        for (int e = 0; all && e < 5; e++) {
            char *f = xfmt("%s.%s", packs[i].path, ext[e]);
            remove_file(f);
            free(f);
        }
        free(keep);
    }
    packs_reload();
    loose_each(drop_loose, &in);
    printf("Packed %zu objects (%zu as deltas) into %.1f KB\n", n, deltas, (double)size / 1024);
    map_free(&in);
    free(it);
    free(tips.v);
    index_free(&ix);
}
