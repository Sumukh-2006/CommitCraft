// index.c: the staging area, in Git's own binary format (versions 2 and 3).
#include "craft.h"
#include <stdlib.h>
#include <string.h>

#ifdef __APPLE__
#define MTIM st_mtimespec
#define CTIM st_ctimespec
#else
#define MTIM st_mtim
#define CTIM st_ctim
#endif

void stat_fill(Stat *s, const struct stat *st) {
    *s = (Stat){(uint32_t)st->CTIM.tv_sec,
                (uint32_t)st->CTIM.tv_nsec,
                (uint32_t)st->MTIM.tv_sec,
                (uint32_t)st->MTIM.tv_nsec,
                (uint32_t)st->st_dev,
                (uint32_t)st->st_ino,
                st->st_uid,
                st->st_gid,
                (uint32_t)st->st_size};
}

static int entry_cmp(const Entry *a, const char *path, int stage) {
    int c = strcmp(a->path, path);
    return c ? c : (int)a->stage - stage;
}

static size_t where(Index *ix, const char *path, int stage) { // first entry not before (path, stage)
    size_t lo = 0, hi = ix->n;
    if (hi && entry_cmp(&ix->e[hi - 1], path, stage) < 0) return hi;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (entry_cmp(&ix->e[m], path, stage) < 0)
            lo = m + 1;
        else
            hi = m;
    }
    return lo;
}

Entry *index_find(Index *ix, const char *path, int stage) {
    size_t i = where(ix, path, stage);
    return i < ix->n && !entry_cmp(&ix->e[i], path, stage) ? &ix->e[i] : NULL;
}

static void cut(Index *ix, size_t i, size_t n) {
    for (size_t k = i; k < i + n; k++) free(ix->e[k].path);
    memmove(ix->e + i, ix->e + i + n, (ix->n - i - n) * sizeof(Entry));
    ix->n -= n;
}

void index_del(Index *ix, const char *path) {
    size_t i = where(ix, path, 0), k = i;
    while (k < ix->n && !strcmp(ix->e[k].path, path)) k++;
    cut(ix, i, k - i);
}

static size_t dir_range(Index *ix, const char *dir, size_t *n) {
    char *d = xfmt("%s/", dir);
    size_t k = strlen(d), i = where(ix, d, 0), j = i;
    while (j < ix->n && !strncmp(ix->e[j].path, d, k)) j++;
    free(d);
    *n = j - i;
    return i;
}

bool index_has_dir(Index *ix, const char *dir) {
    size_t n;
    dir_range(ix, dir, &n);
    return n > 0;
}

bool index_conflicts(Index *ix) {
    for (size_t i = 0; i < ix->n; i++)
        if (ix->e[i].stage) return true;
    return false;
}

Entry *index_put(Index *ix, const char *path, uint32_t mode, const Oid *o, int stage) {
    if (!stage) { // a resolved path replaces its conflict stages, and a file replaces a directory
        size_t n, i = dir_range(ix, path, &n);
        if (n) cut(ix, i, n);
        if (index_find(ix, path, 1) || index_find(ix, path, 2) || index_find(ix, path, 3))
            index_del(ix, path);
        char *p = xstrdup(path);
        for (char *s = strrchr(p, '/'); s; s = strrchr(p, '/')) {
            *s = 0;
            if (index_find(ix, p, 0)) index_del(ix, p);
        }
        free(p);
    }
    size_t i = where(ix, path, stage);
    if (i == ix->n || entry_cmp(&ix->e[i], path, stage)) {
        GROW(ix->e, ix->n, ix->cap);
        memmove(ix->e + i + 1, ix->e + i, (ix->n++ - i) * sizeof(Entry));
        ix->e[i] = (Entry){.path = xstrdup(path), .stage = (uint8_t)stage};
    }
    Entry *e = &ix->e[i];
    e->mode = mode;
    e->oid = *o;
    e->st = (Stat){0};
    return e;
}

bool index_parse(const uint8_t *p, size_t n, Index *ix, const char **err) {
    const uint8_t *s = p + 12;
    Oid sum;
#define BAD(m)        \
    do {              \
        *err = m;     \
        return false; \
    } while (0)
    if (n < 32 || memcmp(p, "DIRC", 4)) BAD("it is not an index");
    uint32_t v = get32(p + 4), count = get32(p + 8);
    if (v != 2 && v != 3) BAD("only index versions 2 and 3 are supported");
    const uint8_t *end = p + n - 20;
    sha1(p, n - 20, &sum);
    if (memcmp(end, ZERO.b, 20) && memcmp(end, sum.b, 20))
        BAD("its checksum does not match"); // zeros: index.skipHash
    for (uint32_t i = 0; i < count; i++) {
        if (end - s < 62) BAD("it ends too early");
        Entry e = {.mode = get32(s + 24)};
        e.st = (Stat){get32(s),      get32(s + 4),  get32(s + 8),  get32(s + 12), get32(s + 16),
                      get32(s + 20), get32(s + 28), get32(s + 32), get32(s + 36)};
        memcpy(e.oid.b, s + 40, 20);
        unsigned flags = (unsigned)s[60] << 8 | s[61];
        size_t h = 62;
        e.stage = flags >> 12 & 3;
        if (flags & 0x4000) {
            if (v < 3 || end - s < 64) BAD("it has a bad flag");
            if (s[62] & 0x60) BAD("sparse checkouts and add -N are not supported");
            h = 64;
        }
        const uint8_t *nul = memchr(s + h, 0, (size_t)(end - s) - h);
        if (!nul || nul == s + h) BAD("a path in it is damaged");
        size_t len = (size_t)(nul - s), full = (len + 8) & ~(size_t)7;
        if (full > (size_t)(end - s)) BAD("it ends too early");
        if (e.mode != 0100644 && e.mode != 0100755 && e.mode != 0120000 && e.mode != 0160000)
            BAD("a mode in it is not supported");
        if (!path_safe((const char *)s + h)) BAD("a path in it is not safe");
        if (ix->n && entry_cmp(&ix->e[ix->n - 1], (const char *)s + h, e.stage) >= 0) BAD("it is not sorted");
        e.path = xstrdup((const char *)s + h);
        GROW(ix->e, ix->n, ix->cap);
        ix->e[ix->n++] = e;
        s += full;
    }
    while (end - s >= 8) {
        size_t k = get32(s + 4);
        if (k > (size_t)(end - s) - 8) BAD("an extension in it is damaged");
        if (s[0] < 'A' || s[0] > 'Z') BAD("it uses a feature that is not supported");
        s += 8 + k;
    }
    if (s != end) BAD("it has extra data");
    return true;
#undef BAD
}

void index_load(Index *ix) {
    Buf b = {0};
    const char *err;
    struct stat st;
    *ix = (Index){0};
    if (!read_file(".git/index", &b)) return;
    if (stat(".git/index", &st)) die("cannot read the index");
    ix->ts = st.MTIM.tv_sec;
    ix->tn = st.MTIM.tv_nsec;
    if (!index_parse((uint8_t *)b.p, b.len, ix, &err)) die("cannot use .git/index: %s", err);
    buf_free(&b);
}

static Lock lock;

void index_lock(void) { lock_take(&lock, ".git/index"); }

void index_save(Index *ix) {
    Buf b = {0};
    uint8_t h[62];
    Oid sum;
    odb_flush(); // never point at an object that is not on disk yet
    memcpy(h, "DIRC\0\0\0\2", 8);
    put32(h + 8, (uint32_t)ix->n);
    buf_add(&b, h, 12);
    for (size_t i = 0; i < ix->n; i++) {
        Entry *e = &ix->e[i];
        size_t len = strlen(e->path);
        // If a file changed in the same instant the old index was written, its timestamps look clean and a
        // newer index would hide that for good. Git's fix: store size 0, which forces a look at the content
        // later.
        bool racy = ix->ts && !e->stage && e->st.ms &&
                    (e->st.ms > ix->ts || (e->st.ms == ix->ts && e->st.mn >= ix->tn));
        if (racy && file_state(ix, e) != SAME) e->st.size = 0;
        const uint32_t w[10] = {e->st.cs,  e->st.cn, e->st.ms,  e->st.mn,  e->st.dev,
                                e->st.ino, e->mode,  e->st.uid, e->st.gid, e->st.size};
        for (int k = 0; k < 10; k++) put32(h + 4 * k, w[k]);
        memcpy(h + 40, e->oid.b, 20);
        h[60] = (uint8_t)(e->stage << 4 | (len > 4095 ? 15 : len >> 8));
        h[61] = len > 4095 ? 255 : (uint8_t)len;
        buf_add(&b, h, 62);
        buf_add(&b, e->path, len);
        buf_add(&b, "\0\0\0\0\0\0\0\0", 8 - (62 + len) % 8);
    }
    sha1(b.p, b.len, &sum);
    buf_add(&b, sum.b, 20);
    lock_commit(&lock, b.p, b.len);
    buf_free(&b);
}

void index_free(Index *ix) {
    for (size_t i = 0; i < ix->n; i++) free(ix->e[i].path);
    free(ix->e);
    *ix = (Index){0};
}
