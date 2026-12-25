// object.c: object names, zlib, loose objects, and one door to every stored object.
#include "craft.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <zlib.h>

const Oid ZERO;
static const char *const names[] = {"", "commit", "tree", "blob", "tag"};

const char *type_name(Type t) { return t >= T_COMMIT && t <= T_TAG ? names[t] : "?"; }

Type type_from(const char *s) {
    for (int i = T_COMMIT; i <= T_TAG; i++)
        if (!strcmp(s, names[i])) return (Type)i;
    return T_NONE;
}

char *hex(const Oid *o) {
    static _Thread_local char out[8][41];
    static _Thread_local int k;
    char *s = out[k++ & 7];
    for (int i = 0; i < 20; i++) {
        s[2 * i] = "0123456789abcdef"[o->b[i] >> 4];
        s[2 * i + 1] = "0123456789abcdef"[o->b[i] & 15];
    }
    s[40] = 0;
    return s;
}

static int nibble(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

bool unhex(const char *s, Oid *o) {
    for (int i = 0; i < 20; i++) {
        int h = nibble(s[2 * i]);
        if (h < 0) return false;
        int l = nibble(s[2 * i + 1]);
        if (l < 0) return false;
        o->b[i] = (uint8_t)(h << 4 | l);
    }
    return true;
}

int oid_cmp(const Oid *a, const Oid *b) { return memcmp(a->b, b->b, 20); }

static void digest(const void *h, size_t hn, const void *p, size_t n, Oid *out) {
    static _Thread_local EVP_MD_CTX *c;
    if (!c && !(c = EVP_MD_CTX_new())) die("out of memory");
    if (!EVP_DigestInit_ex(c, EVP_sha1(), NULL) || !EVP_DigestUpdate(c, h, hn) ||
        !EVP_DigestUpdate(c, p, n) || !EVP_DigestFinal_ex(c, out->b, NULL))
        die("SHA-1 is not available");
}

void sha1(const void *p, size_t n, Oid *out) { digest("", 0, p, n, out); }

void hash_object(Type t, const void *p, size_t n, Oid *out) {
    char h[40];
    int hn = snprintf(h, sizeof h, "%s %zu", type_name(t), n) + 1;
    digest(h, (size_t)hn, p, n, out);
}

static size_t hash_slot(const Oid *o) {
    uint64_t h;
    memcpy(&h, o->b, 8);
    return (size_t)h;
}

uint64_t *map_get(OidMap *m, const Oid *o) {
    if (!m->cap) return NULL;
    for (size_t i = hash_slot(o) & (m->cap - 1); m->used[i]; i = (i + 1) & (m->cap - 1))
        if (oid_eq(&m->k[i], o)) return &m->v[i];
    return NULL;
}

bool map_put(OidMap *m, const Oid *o, uint64_t v) {
    uint64_t *old = map_get(m, o);
    if (old) {
        *old = v;
        return false;
    }
    if (m->n * 3 >= m->cap * 2) {
        OidMap b = {.cap = m->cap ? m->cap * 2 : 64};
        b.k = xmalloc(b.cap * sizeof *b.k);
        b.v = xmalloc(b.cap * sizeof *b.v);
        b.used = xmalloc(b.cap);
        memset(b.used, 0, b.cap);
        for (size_t i = 0; i < m->cap; i++)
            if (m->used[i]) map_put(&b, &m->k[i], m->v[i]);
        map_free(m);
        *m = b;
    }
    size_t i = hash_slot(o) & (m->cap - 1);
    while (m->used[i]) i = (i + 1) & (m->cap - 1);
    m->used[i] = 1;
    m->k[i] = *o;
    m->v[i] = v;
    m->n++;
    return true;
}

void map_free(OidMap *m) {
    free(m->k);
    free(m->v);
    free(m->used);
    *m = (OidMap){0};
}

void deflate_buf(const void *p, size_t n, int level, Buf *out) {
    uLong cap = compressBound(n);
    out->len = 0;
    buf_add(out, NULL, cap);
    if (compress2((Bytef *)out->p, &cap, p, n, level) != Z_OK) die("compression failed");
    out->len = cap;
    out->p[cap] = 0;
}

// A loose object is zlib("<type> <size>\0<data>"). Never trust the size: it only bounds the output.
bool loose_parse(const uint8_t *z, size_t zn, Type *t, Buf *out) {
    z_stream s = {.next_in = (Bytef *)z, .avail_in = (uInt)zn};
    char h[64];
    bool ok = false;
    if (zn > UINT32_MAX || inflateInit(&s) != Z_OK) return false;
    s.next_out = (Bytef *)h;
    s.avail_out = sizeof h;
    int r = inflate(&s, Z_SYNC_FLUSH);
    size_t got = sizeof h - s.avail_out;
    char *nul = memchr(h, 0, got), *sp = nul ? memchr(h, ' ', (size_t)(nul - h)) : NULL;
    if ((r != Z_OK && r != Z_STREAM_END && r != Z_BUF_ERROR) || !sp) goto done;
    *sp = 0;
    char *end;
    errno = 0;
    unsigned long long size = strtoull(sp + 1, &end, 10);
    *t = type_from(h);
    if (!*t || end != nul || end == sp + 1 || errno || size > (unsigned long long)zn * 1040 + 1024)
        goto done; // deflate cannot shrink further
    size_t have = got - (size_t)(nul + 1 - h);
    if (have > size) goto done;
    out->len = 0;
    buf_add(out, NULL, size);
    memcpy(out->p, nul + 1, have);
    char spare;
    for (size_t at = have; r != Z_STREAM_END;) { // the spare byte catches data beyond the stated size
        bool full = at == size;
        s.next_out = full ? (Bytef *)&spare : (Bytef *)out->p + at;
        s.avail_out = full ? 1 : (uInt)(size - at > 1u << 30 ? 1u << 30 : size - at);
        uInt was = s.avail_out;
        r = inflate(&s, Z_NO_FLUSH);
        if (r != Z_OK && r != Z_STREAM_END) goto done;
        size_t w = was - s.avail_out;
        if (full && w) goto done;
        if (!full) at += w;
        if (!w && r == Z_OK && !s.avail_in) goto done;
    }
    ok = s.total_out == (uLong)(nul + 1 - h) + size && !s.avail_in;
done:
    inflateEnd(&s);
    return ok;
}

static void loose_path(const Oid *o, char *p) {
    char *h = hex(o);
    snprintf(p, 80, ".git/objects/%.2s/%s", h, h + 2);
}

// New objects wait under a temporary name until odb_flush. That lets many share one sync, and means a
// half-written file can never sit under a real object name, where a later write would trust it.
static struct {
    char (*tmp)[80];
    Oid *oid;
    size_t n, cap;
} pending;

static OidMap waiting;

static bool loose_has(const Oid *o) {
    char p[80];
    loose_path(o, p);
    return access(p, F_OK) == 0;
}

bool odb_has(const Oid *o) { return map_get(&waiting, o) || loose_has(o) || pack_has(o); }

bool odb_read(const Oid *o, Type *t, Buf *out) {
    char path[80];
    Buf z = {0};
    Oid check;
    if (map_get(&waiting, o)) odb_flush();
    loose_path(o, path);
    if (pack_read(o, t, out)) {
    } else if (read_file(path, &z)) {
        bool ok = loose_parse((uint8_t *)z.p, z.len, t, out);
        buf_free(&z);
        if (!ok) die("object %s is corrupt", hex(o));
    } else { // gc may have just moved it into a pack that is not open yet
        packs_reload();
        if (!pack_read(o, t, out)) return false;
    }
    hash_object(*t, out->p, out->len, &check);
    if (!oid_eq(&check, o)) die("object %s is corrupt: its content hashes to %s", hex(o), hex(&check));
    return true;
}

size_t odb_size(const Oid *o) {
    size_t n = pack_size(o);
    Type t;
    Buf b = {0};
    if (n != SIZE_MAX) return n;
    if (!odb_read(o, &t, &b)) die("object %s is missing", hex(o));
    n = b.len;
    buf_free(&b);
    return n;
}

void odb_need(const Oid *o, Type want, Buf *out) {
    Type t;
    if (!odb_read(o, &t, out)) die("object %s is missing", hex(o));
    if (want && t != want) die("object %s is a %s, expected a %s", hex(o), type_name(t), type_name(want));
}

void odb_write(Type t, const void *p, size_t n, Oid *out) {
    hash_object(t, p, n, out);
    if (odb_has(out)) return;
    char h[40];
    int hn = snprintf(h, sizeof h, "%s %zu", type_name(t), n) + 1;
    Buf raw = {0}, z = {0};
    buf_add(&raw, h, (size_t)hn);
    buf_add(&raw, p, n);
    deflate_buf(raw.p, raw.len, 1, &z);
    char path[80];
    loose_path(out, path);
    make_parents(path);
    if (pending.n == pending.cap) {
        pending.cap = pending.cap ? pending.cap * 2 : 64;
        pending.tmp = xrealloc(pending.tmp, pending.cap * sizeof *pending.tmp);
        pending.oid = xrealloc(pending.oid, pending.cap * sizeof(Oid));
    }
    char *tmp = pending.tmp[pending.n];
    snprintf(tmp, 80, ".git/objects/tmp_obj_%ld_%zu", (long)getpid(), pending.n);
    int fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0444);
    if (fd < 0 && errno == EEXIST) {
        unlink(tmp);
        fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0444);
    }
    if (fd < 0) die("cannot create %s: %s", tmp, strerror(errno));
    write_all(fd, z.p, z.len);
#ifndef __linux__
    fault();
    if (fsync(fd)) die("fsync failed: %s", strerror(errno)); // odb_flush then flushes the drive once for all of them
#endif
    close(fd);
    pending.oid[pending.n++] = *out;
    map_put(&waiting, out, 1);
    buf_free(&raw);
    buf_free(&z);
}

void odb_flush(void) {
    if (!pending.n) return;
#ifdef __linux__ // one call for the whole batch once it is large
    if (pending.n > 16) {
        int fd = open(".git/objects", O_RDONLY | O_CLOEXEC);
        fault();
        if (fd < 0 || syncfs(fd)) die("sync failed");
        close(fd);
    } else
        for (size_t i = 0; i < pending.n; i++) {
            int fd = open(pending.tmp[i], O_RDONLY | O_CLOEXEC);
            if (fd < 0) die("cannot open %s", pending.tmp[i]);
            sync_fd(fd);
            close(fd);
        }
#else
    int last = open(pending.tmp[pending.n - 1], O_RDONLY | O_CLOEXEC);
    if (last < 0) die("cannot open %s", pending.tmp[pending.n - 1]);
    sync_fd(last);
    close(last);
#endif
    bool dirs[256] = {0};
    for (size_t i = 0; i < pending.n; i++) {
        char path[80];
        loose_path(&pending.oid[i], path);
        rename_file(pending.tmp[i], path);
        dirs[pending.oid[i].b[0]] = true;
    }
    for (int i = 0; i < 256; i++)
        if (dirs[i]) {
            char p[40];
            snprintf(p, sizeof p, ".git/objects/%02x/x", i);
            sync_dir_of(p);
        }
    sync_dir_of(".git/objects/x");
    pending.n = 0;
    map_free(&waiting);
}

void loose_each(void (*fn)(const Oid *, const char *, void *), void *ctx) {
    for (int i = 0; i < 256; i++) {
        char d[40], name[60], path[80];
        Oid o;
        struct dirent *e;
        snprintf(d, sizeof d, ".git/objects/%02x", i);
        DIR *dir = opendir(d);
        while (dir && (e = readdir(dir))) {
            snprintf(name, sizeof name, "%02x%.50s", i, e->d_name);
            if (strlen(e->d_name) == 38 && unhex(name, &o)) {
                loose_path(&o, path);
                fn(&o, path, ctx);
            }
        }
        if (dir) closedir(dir);
    }
}

struct pre {
    const char *p;
    Oid hit;
    int n;
};

static void match(const Oid *o, const char *path, void *v) {
    struct pre *q = v;
    (void)path;
    if (!strncmp(hex(o), q->p, strlen(q->p)) && !(q->n && oid_eq(&q->hit, o))) {
        q->hit = *o;
        q->n++;
    }
}

int odb_prefix(const char *pre, Oid *out) {
    struct pre q = {.p = pre};
    odb_flush();
    loose_each(match, &q);
    Oid o;
    int k = pack_prefix(pre, &o);
    if (k && !(q.n && k == 1 && oid_eq(&o, &q.hit))) {
        q.n += k;
        q.hit = o;
    }
    *out = q.hit;
    return q.n > 2 ? 2 : q.n;
}
