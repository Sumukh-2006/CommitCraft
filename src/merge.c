// merge.c: combine two sets of changes made from the same starting point.
#include "craft.h"
#include <stdlib.h>
#include <string.h>

static bool same(const Line *a, const Line *b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (a[i].n != b[i].n || memcmp(a[i].p, b[i].p, a[i].n)) return false;
    return true;
}

static void put(Buf *out, const Lines *l, size_t from, size_t to) {
    for (; from < to; from++) buf_add(out, l->v[from].p, l->v[from].n);
}

static void end_line(Buf *out) {
    if (out->len && out->p[out->len - 1] != '\n') buf_add(out, "\n", 1);
}

typedef enum { OURS, THEIRS, BAD } Take;

typedef struct {
    Take take;
    size_t o0, o1, t0, t1;
} Seg; // where the two sides differ, and what to do there

typedef struct {
    Seg *v;
    size_t n, cap;
} Segs;

static void seg(Segs *s, Take k, size_t o0, size_t o1, size_t t0, size_t t1) {
    GROW(s->v, s->n, s->cap);
    s->v[s->n++] = (Seg){k, o0, o1, t0, t1};
}

// A conflict often holds lines that both sides share. Compare the two sides directly and keep only what
// differs.
static void refine(Segs *s, const Lines *o, const Lines *t, size_t o0, size_t o1, size_t t0, size_t t1) {
    if (o0 == o1 || t0 == t1) {
        seg(s, BAD, o0, o1, t0, t1);
        return;
    }
    Hunk *h;
    size_t n = diff_lines(&(Lines){o->v + o0, o1 - o0}, &(Lines){t->v + t0, t1 - t0}, &h);
    if (!n) seg(s, OURS, o0, o1, t0, t1);
    for (size_t i = 0; i < n; i++) seg(s, BAD, o0 + h[i].a0, o0 + h[i].a1, t0 + h[i].b0, t0 + h[i].b1);
    free(h);
}

// Diff each side against the base. Changes to separate places are both taken. Changes that overlap or touch
// are a conflict, unless both sides did the same thing. Returns the number of conflicts.
int merge_text(const Buf *base, const Buf *ours, const Buf *theirs, const char *on, const char *tn, int deep,
               Buf *out) {
    static const char L[] = "<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<<",
                      E[] = "==================================================",
                      G[] = ">>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>";
    Lines b, o, t;
    Hunk *x, *y;
    Segs s = {0};
    size_t i = 0, j = 0, k = 0, at = 0;
    int bad = 0, w = 7 + 2 * deep; // a merge of merge bases gets longer markers
    lines_split(base->p, base->len, &b);
    lines_split(ours->p, ours->len, &o);
    lines_split(theirs->p, theirs->len, &t);
    size_t nx = diff_lines(&b, &o, &x), ny = diff_lines(&b, &t, &y);
#define OUR(line) \
    (i ? (line) + x[i - 1].b1 - x[i - 1].a1 : (line)) /* the same line in our file, given those before it */
#define THEIR(line) (j ? (line) + y[j - 1].b1 - y[j - 1].a1 : (line))
    while (i < nx || j < ny) {
        if (j == ny || (i < nx && x[i].a1 < y[j].a0)) {
            seg(&s, OURS, x[i].b0, x[i].b1, THEIR(x[i].a0), THEIR(x[i].a1));
            i++;
            continue;
        }
        if (i == nx || y[j].a1 < x[i].a0) {
            seg(&s, THEIRS, OUR(y[j].a0), OUR(y[j].a1), y[j].b0, y[j].b1);
            j++;
            continue;
        }
        size_t lo = x[i].a0 < y[j].a0 ? x[i].a0 : y[j].a0, hi = x[i].a1 > y[j].a1 ? x[i].a1 : y[j].a1,
               o0 = OUR(lo), t0 = THEIR(lo);
        bool alike = x[i].a0 == y[j].a0 && x[i].a1 == y[j].a1 && x[i].b1 - x[i].b0 == y[j].b1 - y[j].b0 &&
                     same(o.v + x[i].b0, t.v + y[j].b0, x[i].b1 - x[i].b0);
        i++;
        j++;
        if (alike) continue;
        for (;;) { // take in every change that reaches this region
            if (i < nx && x[i].a0 <= hi) {
                if (x[i].a1 > hi) hi = x[i].a1;
                i++;
            } else if (j < ny && y[j].a0 <= hi) {
                if (y[j].a1 > hi) hi = y[j].a1;
                j++;
            } else
                break;
        }
        refine(&s, &o, &t, o0, OUR(hi), t0, THEIR(hi));
    }
    for (i = 1; i < s.n; i++) { // conflicts within three lines of each other read better as one
        Seg *a = &s.v[k], *c = &s.v[i];
        if (a->take == BAD && c->take == BAD && c->o0 - a->o1 <= 3) {
            a->o1 = c->o1;
            a->t1 = c->t1;
        } else
            s.v[++k] = *c;
    }
    out->len = 0;
    buf_add(out, "", 0);
    for (i = 0; s.n && i <= k; i++) {
        Seg *a = &s.v[i];
        if (a->take == OURS) continue;
        put(out, &o, at, a->o0);
        at = a->o1;
        if (a->take == THEIRS) {
            put(out, &t, a->t0, a->t1);
            continue;
        }
        bad++;
        end_line(out);
        buf_fmt(out, "%.*s %s\n", w, L, on);
        put(out, &o, a->o0, a->o1);
        end_line(out);
        buf_fmt(out, "%.*s\n", w, E);
        put(out, &t, a->t0, a->t1);
        end_line(out);
        buf_fmt(out, "%.*s %s\n", w, G, tn);
    }
    put(out, &o, at, o.n);
#undef OUR
#undef THEIR
    free(x);
    free(y);
    free(s.v);
    free(b.v);
    free(o.v);
    free(t.v);
    return bad;
}

static void conflict(Conflicts *cf, const char *path, const Change *base, const Change *us,
                     const Change *them) {
    Conflict c = {.path = xstrdup(path)};
    if (base && base->am) {
        c.mode[0] = base->am;
        c.oid[0] = base->a;
    }
    if (us) {
        c.mode[1] = us->bm;
        c.oid[1] = us->b;
    }
    if (them) {
        c.mode[2] = them->bm;
        c.oid[2] = them->b;
    }
    GROW(cf->v, cf->n, cf->cap);
    cf->v[cf->n++] = c;
}

static uint32_t kind(uint32_t m) { return m & 0170000; }

// A free name such as notes~HEAD. It must be free on both sides, or a file already called that would be lost.
static char *aside(Index *ix, const Changes *us, const Changes *them, const char *path, const char *who) {
    char w[160];
    snprintf(w, sizeof w, "%s", who);
    for (char *s = w; *s; s++)
        if (*s == '/') *s = '_';
    char *n = xfmt("%s~%s", path, w);
    for (int i = 0;
         index_find(ix, n, 0) || index_has_dir(ix, n) || change_find(us, n) || change_find(them, n); i++) {
        free(n);
        n = xfmt("%s~%s_%d", path, w, i);
    }
    return n;
}

static bool content(const Change *o, const Change *t, const char *on, const char *tn, int deep,
                    Oid *out) { // true: clean
    if (oid_eq(&o->b, &t->b)) {
        *out = o->b;
        return true;
    }
    if (o->am && oid_eq(&o->a, &o->b)) {
        *out = t->b;
        return true;
    }
    if (o->am && oid_eq(&t->a, &t->b)) {
        *out = o->b;
        return true;
    }
    *out = deep && o->am ? o->a : o->b;
    if (kind(o->bm) != 0100000) return false; // links and submodules cannot be combined
    Buf a = {0}, b = {0}, c = {0}, m = {0};
    bool ok = false;
    if (kind(o->am) == 0100000) odb_need(&o->a, T_BLOB, &a);
    odb_need(&o->b, T_BLOB, &b);
    odb_need(&t->b, T_BLOB, &c);
    if (!looks_binary(a.p, a.len) && !looks_binary(b.p, b.len) && !looks_binary(c.p, c.len)) {
        ok = !merge_text(&a, &b, &c, on, tn, deep, &m);
        odb_write(T_BLOB, m.p, m.len, out);
    }
    buf_free(&a);
    buf_free(&b);
    buf_free(&c);
    buf_free(&m);
    return ok;
}

// `ix` starts as our side. For every path they changed, decide what it should hold. Three outcomes: take a
// version, combine the two, or record a conflict. `deep` is above zero when this only builds a base for
// another merge.
void merge_trees(const Oid *base, const Oid *ours, const Oid *theirs, const char *on, const char *tn,
                 int deep, Oid *out, Conflicts *cf) {
    Changes us, them;
    Index ix;
    *cf = (Conflicts){0};
    tree_diff(base, ours, &us);
    tree_diff(base, theirs, &them);
    tree_to_index(ours, &ix);
    for (size_t i = 0; i < them.n; i++)
        if (!them.v[i].bm && !change_find(&us, them.v[i].path))
            index_del(&ix, them.v[i].path); // first, to make room
    for (size_t i = 0; i < them.n; i++) {
        Change *t = &them.v[i], *o = change_find(&us, t->path), mix;
        char *at = xstrdup(t->path), *p;
        bool clash = false;
        Oid oid = t->b;
        uint32_t mode = t->bm;
        if (o && o->bm == t->bm && oid_eq(&o->b, &t->b)) {
            free(at);
            continue;
        }             // both did the same
        if (!t->bm) { // they removed what we changed: keep ours, and say so
            if (o) {
                conflict(cf, at, o, o, NULL);
                if (deep) index_put(&ix, at, o->am, &o->a, 0);
            }
            free(at);
            continue;
        }
        if (o && !o->bm) {
            clash = true;
            if (deep) {
                mode = t->am;
                oid = t->a;
            }
            o = NULL;
        } // we removed what they changed: bring theirs back
        else if (o && kind(o->bm) !=
                          kind(t->bm)) { // a file here, a link there: keep both, and move the file aside
            if (deep) {
                if (o->am)
                    index_put(&ix, at, o->am, &o->a, 0);
                else
                    index_del(&ix, at);
                conflict(cf, at, o, o, t);
                free(at);
                continue;
            }
            bool ours_moves = kind(o->bm) == 0100000;
            char *n = aside(&ix, &us, &them, at, ours_moves ? on : tn);
            index_put(&ix, ours_moves ? n : at, o->bm, &o->b, 0);
            conflict(cf, ours_moves ? n : at, kind(o->am) == kind(o->bm) ? o : NULL, o, NULL);
            index_put(&ix, ours_moves ? at : n, t->bm, &t->b, 0);
            conflict(cf, ours_moves ? at : n, kind(t->am) == kind(t->bm) ? t : NULL, NULL, t);
            free(n);
            free(at);
            continue;
        } else if (o) {
            clash = o->bm != o->am && t->bm != t->am && o->bm != t->bm;
            mode = o->bm == o->am ? t->bm : o->bm;
            if (!content(o, t, on, tn, deep, &oid)) {
                clash = true;
                if (deep && kind(o->bm) != 0100000) mode = o->am;
            }
        }
        if (!index_find(&ix, at, 0) && index_has_dir(&ix, at)) {
            p = aside(&ix, &us, &them, at, tn);
            free(at);
            at = p;
            clash = true;
        } // a file on one side, a directory on the other
        p = xstrdup(at);
        for (char *s; (s = strrchr(p, '/'));) {
            *s = 0;
            Entry *e = index_find(&ix, p, 0);
            if (!e) continue;
            char *n = aside(&ix, &us, &them, p, on);
            mix = (Change){.path = p, .bm = e->mode, .b = e->oid};
            Change *ou = change_find(&us, p);
            for (size_t k = 0; k < cf->n; k++)
                if (!strcmp(cf->v[k].path, p)) {
                    free(cf->v[k].path);
                    cf->v[k].path = xstrdup(n);
                    ou = NULL;
                    mix.bm = 0;
                }
            Entry was = *e;
            Oid keep = e->oid;
            uint32_t km = was.mode;
            index_del(&ix, p);
            index_put(&ix, n, km, &keep, 0);
            if (mix.bm) conflict(cf, n, ou, &mix, NULL);
            free(n);
        }
        free(p);
        if (mode)
            index_put(&ix, at, mode, &oid, 0);
        else
            index_del(&ix, at);
        if (clash) conflict(cf, at, t, o, t);
        free(at);
    }
    index_to_tree(&ix, out);
    index_free(&ix);
    changes_free(&us);
    changes_free(&them);
}

// Two branches that merged each other before can have several best ancestors. Merge those first, as Git does.
static void base_tree(const Oid *a, const Oid *b, int depth, Oid *out) {
    Oid *v;
    size_t n = merge_bases(a, b, &v);
    Commit c;
    if (!n) {
        hash_object(T_TREE, "", 0, out);
        odb_write(T_TREE, "", 0, out);
        free(v);
        return;
    }
    commit_read(&v[n - 1], &c);
    *out = c.tree;
    commit_free(&c);
    for (size_t i = n - 1; i-- > 0 && depth < 20;) { // oldest first
        Oid under, next;
        Conflicts cf;
        commit_read(&v[i], &c);
        base_tree(&v[i + 1], &v[i], depth + 1, &under);
        merge_trees(&under, out, &c.tree, "Temporary merge branch 1", "Temporary merge branch 2", depth + 1,
                    &next, &cf);
        for (size_t k = 0; k < cf.n; k++) free(cf.v[k].path);
        free(cf.v);
        commit_free(&c);
        *out = next;
    }
    free(v);
}

void merge_base_tree(const Oid *a, const Oid *b, Oid *out) { base_tree(a, b, 0, out); }
