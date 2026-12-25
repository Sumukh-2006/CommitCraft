// diff.c: the shortest edit between two files (Myers, 1986, in linear space), and printing it.
#include "craft.h"
#include <stdlib.h>
#include <string.h>

void lines_split(const char *p, size_t n, Lines *out) { // each line keeps its newline
    size_t cap = 0;
    *out = (Lines){0};
    while (n) {
        const char *nl = memchr(p, '\n', n);
        size_t k = nl ? (size_t)(nl - p) + 1 : n;
        GROW(out->v, out->n, cap);
        out->v[out->n++] = (Line){p, k};
        p += k;
        n -= k;
    }
    if (!out->v) out->v = xmalloc(sizeof *out->v); // an empty file still has somewhere to point
}

// Give equal lines equal numbers, so that comparing two lines is comparing two integers.
static size_t number(const Lines *a, const Lines *b, int *x, int *y) {
    size_t cap = 64;
    while (cap < (a->n + b->n) * 2) cap *= 2;

    struct {
        const Line *l;
        int id;
    } *t = xmalloc(cap * sizeof *t);

    int ids = 0;
    memset(t, 0, cap * sizeof *t);
    for (int side = 0; side < 2; side++) {
        const Lines *s = side ? b : a;
        int *out = side ? y : x;
        for (size_t i = 0; i < s->n; i++) {
            uint64_t h = 14695981039346656037u;
            for (size_t k = 0; k < s->v[i].n; k++) h = (h ^ (uint8_t)s->v[i].p[k]) * 1099511628211u;
            size_t q = (h ^ h >> 29) & (cap - 1);
            while (t[q].l && (t[q].l->n != s->v[i].n || memcmp(t[q].l->p, s->v[i].p, s->v[i].n)))
                q = (q + 1) & (cap - 1);
            if (!t[q].l) {
                t[q].l = &s->v[i];
                t[q].id = ids++;
            }
            out[i] = t[q].id;
        }
    }
    free(t);
    return (size_t)ids;
}

// Search from both ends at once. fwd[k] is how far down file A the best path on diagonal k has come, bwd[k]
// the same from the bottom. Where they meet splits the problem into two smaller ones, so no history is kept.
typedef struct {
    const int *a, *b;
    bool *da, *db;
    long *fwd, *bwd, limit;
} Myers;

static void split(Myers *m, long a0, long a1, long b0, long b1, long *sa, long *sb) {
    long lo = a0 - b1, hi = a1 - b0, f = a0 - b0, z = a1 - b1, f0 = f, f1 = f, z0 = z, z1 = z;
    bool odd = (f - z) & 1;
    long *F = m->fwd, *B = m->bwd;
    F[f] = a0;
    B[z] = a1;
    for (long cost = 1;; cost++) {
        if (f0 > lo)
            F[--f0 - 1] = -1;
        else
            f0++;
        if (f1 < hi)
            F[++f1 + 1] = -1;
        else
            f1--;
        for (long k = f1; k >= f0; k -= 2) {
            long x = F[k - 1] >= F[k + 1] ? F[k - 1] + 1 : F[k + 1], y = x - k;
            while (x < a1 && y < b1 && m->a[x] == m->b[y]) {
                x++;
                y++;
            }
            F[k] = x;
            if (odd && z0 <= k && k <= z1 && B[k] <= x) {
                *sa = x;
                *sb = y;
                return;
            }
        }
        if (z0 > lo)
            B[--z0 - 1] = a1 + 1;
        else
            z0++;
        if (z1 < hi)
            B[++z1 + 1] = a1 + 1;
        else
            z1--;
        for (long k = z1; k >= z0; k -= 2) {
            long x = B[k - 1] < B[k + 1] ? B[k - 1] : B[k + 1] - 1, y = x - k;
            while (x > a0 && y > b0 && m->a[x - 1] == m->b[y - 1]) {
                x--;
                y--;
            }
            B[k] = x;
            if (!odd && f0 <= k && k <= f1 && x <= F[k]) {
                *sa = x;
                *sb = y;
                return;
            }
        }
        if (cost >= m->limit) { // the files have little in common: settle for a good split
            long best = -1, bs = 0, rest = -1, rs = 0;
            for (long k = f1; k >= f0; k -= 2) {
                long x = F[k] < a1 ? F[k] : a1, y = x - k;
                if (y > b1) {
                    y = b1;
                    x = y + k;
                }
                if (x + y > best) {
                    best = x + y;
                    bs = x;
                }
            }
            for (long k = z1; k >= z0; k -= 2) {
                long x = B[k] > a0 ? B[k] : a0, y = x - k;
                if (y < b0) {
                    y = b0;
                    x = y + k;
                }
                if (rest < 0 || x + y < rest) {
                    rest = x + y;
                    rs = x;
                }
            }
            if ((a1 + b1) - rest < best - (a0 + b0)) {
                *sa = bs;
                *sb = best - bs;
            } else {
                *sa = rs;
                *sb = rest - rs;
            }
            return;
        }
    }
}

static void solve(Myers *m, long a0, long a1, long b0, long b1) {
    while (a0 < a1 && b0 < b1 && m->a[a0] == m->b[b0]) {
        a0++;
        b0++;
    }
    while (a0 < a1 && b0 < b1 && m->a[a1 - 1] == m->b[b1 - 1]) {
        a1--;
        b1--;
    }
    if (a0 == a1) {
        for (; b0 < b1; b0++) m->db[b0] = true;
        return;
    }
    if (b0 == b1) {
        for (; a0 < a1; a0++) m->da[a0] = true;
        return;
    }
    long x, y;
    split(m, a0, a1, b0, b1, &x, &y);
    solve(m, a0, x, b0, y);
    solve(m, x, a1, y, b1);
}

// Adding a function between two others can be drawn in several equal ways. Slide each block of changed lines
// next to a change in the other file if it can reach one, otherwise as low as it goes. This is Git's rule, so
// merges line up alike.
typedef struct {
    const int *id;
    bool *d;
    size_t n, s, e;
} Block; // changed lines s..e, possibly none

static bool up(Block *b) {
    if (!b->s || b->id[b->s - 1] != b->id[b->e - 1]) return false;
    b->d[--b->s] = true;
    b->d[--b->e] = false;
    while (b->s && b->d[b->s - 1]) b->s--;
    return true;
}

static bool down(Block *b) {
    if (b->e >= b->n || b->id[b->s] != b->id[b->e]) return false;
    b->d[b->s++] = false;
    b->d[b->e++] = true;
    while (b->e < b->n && b->d[b->e]) b->e++;
    return true;
}

static void prev(Block *b) {
    b->e = b->s - 1;
    for (b->s = b->e; b->s && b->d[b->s - 1]; b->s--) {
    }
}

static bool next(Block *b) {
    if (b->e >= b->n) return false;
    b->s = b->e + 1;
    for (b->e = b->s; b->e < b->n && b->d[b->e]; b->e++) {
    }
    return true;
}

static void slide(const int *id, bool *d, size_t n, const int *oid, bool *od, size_t on) {
    Block g = {id, d, n, 0, 0}, o = {oid, od, on, 0, 0}; // the same place in each file
    while (g.e < n && d[g.e]) g.e++;
    while (o.e < on && od[o.e]) o.e++;
    do {
        if (g.s != g.e) {
            size_t size, first;
            bool meets;
            do { // sliding into another block joins them, so start again
                size = g.e - g.s;
                while (up(&g)) prev(&o);
                first = g.e;
                meets = o.e > o.s;
                while (down(&g)) {
                    next(&o);
                    meets |= o.e > o.s;
                }
            } while (size != g.e - g.s);
            if (g.e != first && meets)
                while (o.s == o.e) {
                    up(&g);
                    prev(&o);
                }
        }
    } while (next(&g) && next(&o));
}

size_t diff_lines(const Lines *a, const Lines *b, Hunk **out) {
    size_t n = a->n, m = b->n, hn = 0, hc = 0;
    Hunk *h = NULL;
    int *x = xmalloc(n * sizeof(int)), *y = xmalloc(m * sizeof(int));
    bool *da = xmalloc(n + 1), *db = xmalloc(m + 1);
    memset(da, 0, n + 1);
    memset(db, 0, m + 1);
    long *f = xmalloc((n + m + 5) * 2 * sizeof(long)), root = 1;
    while (root * root < (long)(n + m)) root++;
    size_t kinds = number(a, b, x, y), cn = 0, cm = 0;
    // A line that is not in the other file at all must be a change. Set those aside, and search among the
    // rest.
    int *cx = xmalloc(n * sizeof(int)), *cy = xmalloc(m * sizeof(int));
    uint8_t *in = xmalloc(kinds + 1);
    memset(in, 0, kinds + 1);
    for (size_t i = 0; i < n; i++) in[x[i]] |= 1;
    for (size_t i = 0; i < m; i++) in[y[i]] |= 2;
    for (size_t i = 0; i < n; i++)
        if (in[x[i]] == 3) cx[cn++] = x[i];
    for (size_t i = 0; i < m; i++)
        if (in[y[i]] == 3) cy[cm++] = y[i];
    Myers s = {cx, cy, da, db, f + m + 2, f + (n + m + 5) + m + 2, root > 1024 ? root : 1024};
    solve(&s, 0, (long)cn, 0, (long)cm);
    for (size_t i = n; i-- > 0;) da[i] = in[x[i]] == 3 ? da[--cn] : true;
    for (size_t i = m; i-- > 0;) db[i] = in[y[i]] == 3 ? db[--cm] : true;
    free(cx);
    free(cy);
    free(in);
    slide(x, da, n, y, db, m);
    slide(y, db, m, x, da, n);
    for (size_t i = 0, j = 0; i < n || j < m;) {
        if (!da[i] && !db[j] && i < n && j < m) {
            i++;
            j++;
            continue;
        }
        Hunk k = {i, i, j, j};
        while (k.a1 < n && da[k.a1]) k.a1++;
        while (k.b1 < m && db[k.b1]) k.b1++;
        GROW(h, hn, hc);
        h[hn++] = k;
        i = k.a1;
        j = k.b1;
    }
    free(x);
    free(y);
    free(da);
    free(db);
    free(f);
    *out = h;
    return hn;
}

bool looks_binary(const char *p, size_t n) { return n && memchr(p, 0, n < 8000 ? n : 8000) != NULL; }

char *quote(const char *path) {
    bool odd = false;
    Buf b = {0};
    for (const uint8_t *s = (const uint8_t *)path; *s; s++)
        odd |= *s < 32 || *s > 126 || *s == '"' || *s == '\\';
    if (!odd) return xstrdup(path);
    buf_str(&b, "\"");
    for (const uint8_t *s = (const uint8_t *)path; *s; s++) {
        const char *k = *s ? strchr("\aa\bb\tt\nn\vv\ff\rr\"\"\\\\", *s) : NULL;
        if (k && (*s < 14 || *s == '"' || *s == '\\')) {
            char e[3] = {'\\', k[1], 0};
            buf_str(&b, e);
        } else if (*s < 32 || *s > 126)
            buf_fmt(&b, "\\%03o", *s);
        else
            buf_add(&b, s, 1);
    }
    buf_str(&b, "\"");
    return b.p;
}

#define C(on, code) ((on) ? "\033[" code "m" : "")

static void side(FILE *f, char mark, const Lines *l, size_t from, size_t to, const char *col,
                 const char *off) {
    for (size_t i = from; i < to; i++) {
        size_t n = l->v[i].n;
        bool nl = l->v[i].p[n - 1] == '\n';
        fprintf(f, "%s%c", col, mark);
        fwrite(l->v[i].p, 1, n - nl, f);
        fprintf(f, "%s\n", off);
        if (!nl) fputs("\\ No newline at end of file\n", f);
    }
}

static void range(FILE *f, char sign, size_t from, size_t to) {
    fprintf(f, "%c%zu", sign, to > from ? from + 1 : from);
    if (to - from != 1) fprintf(f, ",%zu", to - from);
}

void diff_print(FILE *f, const char *path, uint32_t am, const Oid *ao, const Buf *a, uint32_t bm,
                const Oid *bo, const Buf *b, bool color) {
    char *pa = xfmt("a/%s", path), *pb = xfmt("b/%s", path), *qa = quote(pa), *qb = quote(pb);
    const char *B = C(color, "1"), *R = C(color, "0"), *H = C(color, "36"), *M = C(color, "31"),
               *P = C(color, "32");
    fprintf(f, "%sdiff --git %s %s\n", B, qa, qb);
    if (!am)
        fprintf(f, "new file mode %o\n", bm);
    else if (!bm)
        fprintf(f, "deleted file mode %o\n", am);
    else if (am != bm)
        fprintf(f, "old mode %o\nnew mode %o\n", am, bm);
    if (!oid_eq(ao, bo)) {
        fprintf(f, "index %.7s..%.7s", hex(ao), hex(bo));
        if (am == bm) fprintf(f, " %o", am);
        fputc('\n', f);
        if (looks_binary(a->p, a->len) || looks_binary(b->p, b->len))
            fprintf(f, "Binary files %s and %s differ\n%s", am ? qa : "/dev/null", bm ? qb : "/dev/null", R);
        else {
            Lines x, y;
            Hunk *h;
            lines_split(a->p, a->len, &x);
            lines_split(b->p, b->len, &y);
            const char *tab = strchr(path, ' ') ? "\t" : "";
            size_t n = diff_lines(&x, &y, &h);
            if (n)
                fprintf(f, "--- %s%s\n+++ %s%s\n", am ? qa : "/dev/null", am ? tab : "",
                        bm ? qb : "/dev/null", bm ? tab : "");
            fputs(R, f);
            for (size_t i = 0, j; i < n;
                 i = j) { // changes with up to six quiet lines between them share a hunk
                for (j = i + 1; j < n && h[j].a0 - h[j - 1].a1 <= 6; j++) {
                }
                size_t pre = h[i].a0 < 3 ? h[i].a0 : 3, post = x.n - h[j - 1].a1 < 3 ? x.n - h[j - 1].a1 : 3;
                fprintf(f, "%s@@ ", H);
                range(f, '-', h[i].a0 - pre, h[j - 1].a1 + post);
                fputc(' ', f);
                range(f, '+', h[i].b0 - pre, h[j - 1].b1 + post);
                fprintf(f, " @@%s\n", R);
                for (size_t k = i; k < j; k++) {
                    side(f, ' ', &x, k == i ? h[k].a0 - pre : h[k - 1].a1, h[k].a0, "", "");
                    side(f, '-', &x, h[k].a0, h[k].a1, M, R);
                    side(f, '+', &y, h[k].b0, h[k].b1, P, R);
                }
                side(f, ' ', &x, h[j - 1].a1, h[j - 1].a1 + post, "", "");
            }
            free(h);
            free(x.v);
            free(y.v);
        }
    } else
        fputs(R, f);
    free(pa);
    free(pb);
    free(qa);
    free(qb);
}

static void load(uint32_t mode, const Oid *o, Buf *b) {
    b->len = 0;
    buf_add(b, "", 0);
    if (mode == 0160000)
        buf_fmt(b, "Subproject commit %s\n", hex(o));
    else if (mode)
        odb_need(o, T_BLOB, b);
}

void changes_print(FILE *f, const Changes *c, bool color) {
    Buf a = {0}, b = {0}, none = {0};
    for (size_t i = 0; i < c->n; i++) {
        const Change *x = &c->v[i];
        load(x->am, &x->a, &a);
        load(x->bm, &x->b, &b);
        if (x->am && x->bm &&
            (x->am & 0170000) != (x->bm & 0170000)) { // a file became a link: remove, then add
            diff_print(f, x->path, x->am, &x->a, &a, 0, &ZERO, &none, color);
            diff_print(f, x->path, 0, &ZERO, &none, x->bm, &x->b, &b, color);
        } else
            diff_print(f, x->path, x->am, &x->a, &a, x->bm, &x->b, &b, color);
    }
    buf_free(&a);
    buf_free(&b);
}

void changes_stat(FILE *f, const Changes *c, bool color) {
    Buf a = {0}, b = {0};
    size_t wide = 0, add = 0, del = 0, *v = xmalloc((c->n + 1) * 2 * sizeof *v), top = 0;
    for (size_t i = 0; i < c->n; i++) {
        const Change *x = &c->v[i];
        Lines p, q;
        Hunk *h;
        char *n = quote(x->path);
        if (strlen(n) > wide) wide = strlen(n);
        free(n);
        load(x->am, &x->a, &a);
        load(x->bm, &x->b, &b);
        v[2 * i] = v[2 * i + 1] = 0;
        if (looks_binary(a.p, a.len) || looks_binary(b.p, b.len)) {
            v[2 * i] = SIZE_MAX;
            continue;
        }
        lines_split(a.p, a.len, &p);
        lines_split(b.p, b.len, &q);
        size_t k = diff_lines(&p, &q, &h);
        for (size_t j = 0; j < k; j++) {
            v[2 * i] += h[j].b1 - h[j].b0;
            v[2 * i + 1] += h[j].a1 - h[j].a0;
        }
        add += v[2 * i];
        del += v[2 * i + 1];
        if (v[2 * i] + v[2 * i + 1] > top) top = v[2 * i] + v[2 * i + 1];
        free(h);
        free(p.v);
        free(q.v);
    }
    for (size_t i = 0; i < c->n; i++) {
        char *n = quote(c->v[i].path);
        fprintf(f, " %-*s | ", (int)wide, n);
        free(n);
        if (v[2 * i] == SIZE_MAX) {
            fputs("binary\n", f);
            continue;
        }
        size_t scale = top > 40 ? top : 40, p = (v[2 * i] * 40 + scale - 1) / scale,
               m = (v[2 * i + 1] * 40 + scale - 1) / scale;
        fprintf(f, "%4zu %s", v[2 * i] + v[2 * i + 1], C(color, "32"));
        while (p--) fputc('+', f);
        fputs(C(color, "31"), f);
        while (m--) fputc('-', f);
        fprintf(f, "%s\n", C(color, "0"));
    }
    if (c->n)
        fprintf(f, " %zu file%s changed, %zu added, %zu removed\n", c->n, c->n == 1 ? "" : "s", add, del);
    free(v);
    buf_free(&a);
    buf_free(&b);
}
