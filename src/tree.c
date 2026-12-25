// tree.c: directory snapshots, comparing two of them, and which paths are safe to write.
#include "craft.h"
#include <stdlib.h>
#include <string.h>

bool tree_next(const uint8_t **p, const uint8_t *end, TreeEnt *e) {
    const uint8_t *s = *p;
    uint32_t m = 0;
    if (s == end) return false;
    const uint8_t *sp = memchr(s, ' ', (size_t)(end - s) > 7 ? 7 : (size_t)(end - s));
    if (!sp || sp == s) return false;
    for (; s < sp; s++) {
        if (*s < '0' || *s > '7') return false;
        m = m * 8 + (*s - '0');
    }
    const uint8_t *nul = memchr(sp + 1, 0, (size_t)(end - sp - 1));
    if (!nul || nul == sp + 1 || end - nul < 21) return false;
    if (m == 0100664) m = 0100644; // written by very old versions of Git
    if (m != 0100644 && m != 0100755 && m != 0120000 && m != 040000 && m != 0160000) return false;
    e->mode = m;
    e->name = (const char *)sp + 1;
    memcpy(e->oid.b, nul + 1, 20);
    *p = nul + 21;
    return true;
}

typedef struct {
    Buf b;
    const uint8_t *p, *end;
    TreeEnt e;
    bool more;
    const Oid *o;
} Walk;

static void step(Walk *w) {
    w->more = tree_next(&w->p, w->end, &w->e);
    if (!w->more && w->p != w->end) die("tree %s is malformed", hex(w->o));
    if (w->more && strchr(w->e.name, '/')) die("tree %s has a name with a slash in it", hex(w->o));
}

static void walk(Walk *w, const Oid *o) {
    *w = (Walk){.o = o};
    if (!o) return;
    odb_need(o, T_TREE, &w->b);
    w->p = (uint8_t *)w->b.p;
    w->end = w->p + w->b.len;
    step(w);
}

static int ent_cmp(const TreeEnt *a, const TreeEnt *b) { // trees sort a directory as if its name ended in "/"
    size_t x = strlen(a->name), y = strlen(b->name), n = x < y ? x : y;
    int c = memcmp(a->name, b->name, n);
    if (c) return c;
    uint8_t p = a->name[n]          ? (uint8_t)a->name[n]
                : a->mode == 040000 ? '/'
                                    : 0,
            q = b->name[n]          ? (uint8_t)b->name[n]
                : b->mode == 040000 ? '/'
                                    : 0;
    return (int)p - (int)q;
}

static void diff(const Oid *a, const Oid *b, const char *pre, int depth, Changes *out) {
    Walk x, y;
    if (depth > 512) die("directories are nested too deeply");
    walk(&x, a);
    walk(&y, b);
    while (x.more || y.more) {
        int c = !x.more ? 1 : !y.more ? -1 : ent_cmp(&x.e, &y.e);
        const TreeEnt *e = c <= 0 ? &x.e : &y.e, *f = c == 0 ? &y.e : NULL;
        if (!f || f->mode != e->mode || !oid_eq(&f->oid, &e->oid)) {
            char *path = xfmt("%s%s", pre, e->name);
            if (e->mode == 040000) {
                char *sub = xfmt("%s/", path);
                diff(c <= 0 ? &x.e.oid : NULL, c >= 0 ? &y.e.oid : NULL, sub, depth + 1, out);
                free(sub);
                free(path);
            } else {
                Change ch = {.path = path};
                if (c <= 0) {
                    ch.am = x.e.mode;
                    ch.a = x.e.oid;
                }
                if (c >= 0) {
                    ch.bm = y.e.mode;
                    ch.b = y.e.oid;
                }
                GROW(out->v, out->n, out->cap);
                out->v[out->n++] = ch;
            }
        }
        if (c <= 0) step(&x);
        if (c >= 0) step(&y);
    }
    buf_free(&x.b);
    buf_free(&y.b);
}

static int by_path(const void *a, const void *b) {
    return strcmp(((const Change *)a)->path, ((const Change *)b)->path);
}

void tree_diff(const Oid *a, const Oid *b, Changes *out) {
    *out = (Changes){0};
    if (a && b && oid_eq(a, b)) return;
    diff(a, b, "", 0, out);
    if (out->n) qsort(out->v, out->n, sizeof *out->v, by_path);
    for (size_t i = 0; i + 1 < out->n; i++)
        if (!strcmp(out->v[i].path, out->v[i + 1].path)) die("a tree names %s twice", out->v[i].path);
}

void changes_free(Changes *c) {
    for (size_t i = 0; i < c->n; i++) free(c->v[i].path);
    free(c->v);
    *c = (Changes){0};
}

void tree_to_index(const Oid *t, Index *ix) {
    Changes c;
    *ix = (Index){0};
    tree_diff(NULL, t, &c);
    for (size_t i = 0; i < c.n; i++) index_put(ix, c.v[i].path, c.v[i].bm, &c.v[i].b, 0);
    changes_free(&c);
}

// The index is sorted by full path, which is exactly tree order, so each directory is one unbroken run.
static void write_dir(Entry *e, size_t n, size_t skip, Oid *out) {
    Buf b = {0};
    for (size_t i = 0; i < n;) {
        const char *name = e[i].path + skip, *slash = strchr(name, '/');
        Oid o = e[i].oid;
        if (!slash) {
            buf_fmt(&b, "%o %s", e[i].mode, name);
            i++;
        } else {
            size_t k = (size_t)(slash + 1 - name), j = i;
            while (j < n && !strncmp(e[j].path + skip, name, k)) j++;
            write_dir(e + i, j - i, skip + k, &o);
            buf_fmt(&b, "40000 %.*s", (int)k - 1, name);
            i = j;
        }
        buf_add(&b, "", 1);
        buf_add(&b, o.b, 20);
    }
    odb_write(T_TREE, b.p ? b.p : "", b.len, out);
    buf_free(&b);
}

void index_to_tree(Index *ix, Oid *out) {
    if (index_conflicts(ix)) die("some files still have conflicts. Fix them, then add them.");
    write_dir(ix->e, ix->n, 0, out);
}

// A cloned repository chooses its own file names. One that lands inside .git could run code, so refuse any
// name that some file system would treat as ".git": other cases, NTFS short names, trailing dots and
// spaces, streams (":"), backslashes, and characters that macOS ignores.
static bool is_dot_git(const char *s, size_t n) {
    char k[8];
    size_t m = 0;
    for (size_t i = 0; i < n;) {
        const uint8_t *u = (const uint8_t *)s + i;
        if (n - i >= 3 && u[0] == 0xe2 &&
            ((u[1] == 0x80 && ((u[2] >= 0x8c && u[2] <= 0x8f) || (u[2] >= 0xaa && u[2] <= 0xae))) ||
             (u[1] == 0x81 && u[2] >= 0xaa && u[2] <= 0xaf))) {
            i += 3;
            continue;
        }
        if (n - i >= 3 && u[0] == 0xef && u[1] == 0xbb && u[2] == 0xbf) {
            i += 3;
            continue;
        }
        if (*u == ':') break;
        char c = *u >= 'A' && *u <= 'Z' ? (char)(*u + 32) : (char)*u;
        if ((m >= 4 && !memcmp(k, ".git", 4)) || (m >= 5 && !memcmp(k, "git~1", 5))) {
            if (c != '.' && c != ' ') return false;
        } else {
            if (m == 7) return false;
            k[m++] = c;
        }
        i++;
    }
    return (m == 4 && !memcmp(k, ".git", 4)) || (m == 5 && !memcmp(k, "git~1", 5));
}

bool path_safe(const char *path) {
    if (!*path || strlen(path) > 1000) return false;
    for (const char *s = path;; s++) {
        size_t n = strcspn(s, "/\\");
        if ((!n && s[n] != '\\') || (n == 1 && s[0] == '.') || (n == 2 && s[0] == '.' && s[1] == '.') ||
            is_dot_git(s, n))
            return false;
        s += n;
        if (!*s) return true;
    }
}

Change *change_find(const Changes *c, const char *path) {
    size_t lo = 0, hi = c->n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        int k = strcmp(c->v[m].path, path);
        if (!k) return &c->v[m];
        if (k < 0)
            lo = m + 1;
        else
            hi = m;
    }
    return NULL;
}
